#include "gui/components/components.hpp"
#include "lua/lua_manager.hpp"
#include "renderer/renderer.hpp"
#include "views/view.hpp"

#include <atomic>
#include <chrono>
#include <comdef.h>
#include <cstdlib>
#include <curl/curl.h>
#include <d3d11.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <imgui.h>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

namespace big
{
	ID3D11Device* g_device = nullptr;

	// ---------------------------------------------------------------------
	// Config
	// ---------------------------------------------------------------------

	static const char* kHeaderBaseUrl = "https://kaos.bot.nu/images/header/";

	// Leave this on. If downloads start failing because of certificate problems
	// on your machine, fix the cert/CA bundle instead of disabling verification,
	// since the downloaded bytes are fed straight into the image decoder.
	static constexpr bool kVerifyTLS = true;

	static constexpr size_t kMaxDownloadBytes = 8 * 1024 * 1024; // 8 MB hard cap per download

	// ---------------------------------------------------------------------
	// State (everything here is cleaned up by heading_shutdown())
	// ---------------------------------------------------------------------

	static int g_header_img_w = 0;
	static int g_header_img_h = 0;

	static ID3D11ShaderResourceView* g_header_texture = nullptr;

	// Single background worker. Never detached, so it can be joined on unload.
	static std::thread g_worker;
	static std::atomic<bool> g_worker_busy{false};
	static std::atomic<bool> g_abort{false};

	// ---------------------------------------------------------------------
	// Helpers
	// ---------------------------------------------------------------------

	// True when the filename is safe to use as a path component / URL suffix.
	// require_header_png = true is used for names scraped from the server index.
	static bool IsSafeFilename(const std::string& name, bool require_header_png)
	{
		if (name.empty() || name.size() > 64)
		{
			return false;
		}
		if (name.find("..") != std::string::npos)
		{
			return false;
		}

		for (unsigned char c : name)
		{
			bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
			if (!ok)
			{
				return false;
			}
		}

		if (require_header_png)
		{
			if (name.rfind("header", 0) != 0)
			{
				return false;
			}
			if (name.size() < 5 || name.compare(name.size() - 4, 4, ".png") != 0)
			{
				return false;
			}
		}

		return true;
	}

	static size_t WriteCallback(void* contents, size_t size, size_t nmemb, void* userp)
	{
		auto* buf          = static_cast<std::vector<unsigned char>*>(userp);
		const size_t bytes = size * nmemb;

		if (buf->size() + bytes > kMaxDownloadBytes)
		{
			return 0; // abort transfer (size cap)
		}

		buf->insert(buf->end(), static_cast<unsigned char*>(contents), static_cast<unsigned char*>(contents) + bytes);
		return bytes;
	}

	static size_t WriteStringCallback(void* contents, size_t size, size_t nmemb, void* userp)
	{
		auto* str          = static_cast<std::string*>(userp);
		const size_t bytes = size * nmemb;

		if (str->size() + bytes > kMaxDownloadBytes)
		{
			return 0;
		}

		str->append(static_cast<char*>(contents), bytes);
		return bytes;
	}

	// Called periodically by curl. Returning nonzero aborts the transfer immediately,
	// which is what lets unload join the worker thread quickly.
	static int XferProgress(void*, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
	{
		return (g_abort.load() || !g_running) ? 1 : 0;
	}

	static void ConfigureCurl(CURL* curl)
	{
		curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L); // required when using curl from non-main threads
		curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
		curl_easy_setopt(curl, CURLOPT_USERAGENT, "Chronix/1.0");
		curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
		curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
		curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, kVerifyTLS ? 1L : 0L);
		curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, kVerifyTLS ? 2L : 0L);
		curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
		curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, XferProgress);
	}

	static std::filesystem::path GetHeaderImagePath(const std::string& filename)
	{
		const char* appdata = std::getenv("APPDATA");
		std::filesystem::path path = (appdata ? std::filesystem::path(appdata) : std::filesystem::current_path()) / "Chronix" / "images" / "header";

		std::error_code ec;
		std::filesystem::create_directories(path, ec);
		return path / filename;
	}

	// Write to a temp file and rename, so the render thread never reads a half-written image.
	static bool WriteFileAtomic(const std::filesystem::path& final_path, const std::vector<unsigned char>& data)
	{
		std::filesystem::path tmp = final_path;
		tmp += ".tmp";

		{
			std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
			if (!out.is_open())
			{
				return false;
			}
			out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
			if (!out.good())
			{
				return false;
			}
		}

		std::error_code ec;
		std::filesystem::rename(tmp, final_path, ec);
		if (ec)
		{
			std::filesystem::remove(tmp, ec);
			return false;
		}
		return true;
	}

	static bool DownloadToMemory(const std::string& url, std::vector<unsigned char>& out_buffer)
	{
		CURL* curl = curl_easy_init();
		if (!curl)
		{
			return false;
		}

		ConfigureCurl(curl);
		curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
		curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
		curl_easy_setopt(curl, CURLOPT_WRITEDATA, &out_buffer);

		CURLcode res   = curl_easy_perform(curl);
		long http_code = 0;
		curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
		curl_easy_cleanup(curl);

		return (res == CURLE_OK && http_code == 200 && !out_buffer.empty());
	}

	// ---------------------------------------------------------------------
	// Worker jobs (these run on g_worker, never on the render thread)
	// ---------------------------------------------------------------------

	static void DownloadHeaderJob(std::string filename)
	{
		if (!IsSafeFilename(filename, false))
		{
			return;
		}

		std::filesystem::path local_path = GetHeaderImagePath(filename);
		std::error_code ec;
		if (std::filesystem::exists(local_path, ec))
		{
			return;
		}

		std::vector<unsigned char> buffer;
		if (DownloadToMemory(std::string(kHeaderBaseUrl) + filename, buffer))
		{
			WriteFileAtomic(local_path, buffer);
		}
	}

	static void SyncHeaderImagesJob()
	{
		std::string index_html;
		CURL* curl = curl_easy_init();
		if (!curl)
		{
			return;
		}

		ConfigureCurl(curl);
		curl_easy_setopt(curl, CURLOPT_URL, kHeaderBaseUrl);
		curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteStringCallback);
		curl_easy_setopt(curl, CURLOPT_WRITEDATA, &index_html);

		CURLcode res = curl_easy_perform(curl);
		curl_easy_cleanup(curl);

		if (res != CURLE_OK || index_html.empty())
		{
			return;
		}

		size_t pos = 0;
		while ((pos = index_html.find("header", pos)) != std::string::npos)
		{
			if (g_abort || !g_running)
			{
				return;
			}

			size_t end_pos = index_html.find(".png", pos);
			if (end_pos != std::string::npos && end_pos - pos < 20)
			{
				std::string filename = index_html.substr(pos, (end_pos + 4) - pos);
				if (IsSafeFilename(filename, true))
				{
					std::filesystem::path local_path = GetHeaderImagePath(filename);
					std::error_code ec;
					if (!std::filesystem::exists(local_path, ec))
					{
						std::vector<unsigned char> buffer;
						if (DownloadToMemory(std::string(kHeaderBaseUrl) + filename, buffer))
						{
							WriteFileAtomic(local_path, buffer);
						}
					}
				}
			}
			pos += 6;
		}
	}

	// Starts a job on the worker if it is idle. Returns false if the worker is busy
	// (caller just tries again later).
	static bool StartWorker(std::function<void()> job)
	{
		if (g_abort || !g_running)
		{
			return false;
		}
		if (g_worker_busy.exchange(true))
		{
			return false;
		}

		if (g_worker.joinable())
		{
			g_worker.join(); // previous job already finished, this returns immediately
		}

		g_worker = std::thread([job = std::move(job)]() {
			job();
			g_worker_busy = false;
		});
		return true;
	}

	// ---------------------------------------------------------------------
	// Texture loading (render thread, local files only: no network, never blocks)
	// ---------------------------------------------------------------------

	static ID3D11ShaderResourceView* CreateTextureFromMemory(const std::vector<unsigned char>& buffer, ID3D11Device* device)
	{
		int width, height, channels;
		unsigned char* image_data = stbi_load_from_memory(buffer.data(), (int)buffer.size(), &width, &height, &channels, 4);
		if (!image_data)
		{
			return nullptr;
		}

		D3D11_TEXTURE2D_DESC textureDesc = {};
		textureDesc.Width                = width;
		textureDesc.Height               = height;
		textureDesc.MipLevels            = 1;
		textureDesc.ArraySize            = 1;
		textureDesc.Format               = DXGI_FORMAT_R8G8B8A8_UNORM;
		textureDesc.SampleDesc.Count     = 1;
		textureDesc.Usage                = D3D11_USAGE_DEFAULT;
		textureDesc.BindFlags            = D3D11_BIND_SHADER_RESOURCE;

		D3D11_SUBRESOURCE_DATA initData = {};
		initData.pSysMem                = image_data;
		initData.SysMemPitch            = width * 4;

		ID3D11Texture2D* texture = nullptr;
		HRESULT hr               = device->CreateTexture2D(&textureDesc, &initData, &texture);
		if (FAILED(hr))
		{
			stbi_image_free(image_data);
			return nullptr;
		}

		ID3D11ShaderResourceView* textureView   = nullptr;
		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
		srvDesc.Format                          = textureDesc.Format;
		srvDesc.ViewDimension                   = D3D11_SRV_DIMENSION_TEXTURE2D;
		srvDesc.Texture2D.MipLevels             = 1;

		hr = device->CreateShaderResourceView(texture, &srvDesc, &textureView);
		texture->Release();
		stbi_image_free(image_data);

		if (FAILED(hr))
		{
			return nullptr;
		}

		// Only publish the dimensions once the texture really exists
		g_header_img_w = width;
		g_header_img_h = height;
		return textureView;
	}

	// Returns nullptr if the file is not on disk yet (the worker is fetching it).
	static ID3D11ShaderResourceView* LoadHeaderImageFromDisk(const std::string& filename, ID3D11Device* device)
	{
		if (!device || !IsSafeFilename(filename, false))
		{
			return nullptr;
		}

		std::filesystem::path local_path = GetHeaderImagePath(filename);
		std::error_code ec;
		if (!std::filesystem::exists(local_path, ec))
		{
			return nullptr;
		}

		std::ifstream file(local_path, std::ios::binary | std::ios::ate);
		if (!file.is_open())
		{
			return nullptr;
		}

		std::streamsize size = file.tellg();
		if (size <= 0 || static_cast<size_t>(size) > kMaxDownloadBytes)
		{
			return nullptr;
		}

		file.seekg(0, std::ios::beg);
		std::vector<unsigned char> buffer(static_cast<size_t>(size));
		if (!file.read(reinterpret_cast<char*>(buffer.data()), size))
		{
			return nullptr;
		}

		return CreateTextureFromMemory(buffer, device);
	}

	// ---------------------------------------------------------------------
	// Shutdown. Call from the main thread's unload sequence AFTER hooks are
	// disabled and drained, and BEFORE the renderer / D3D device is destroyed.
	// ---------------------------------------------------------------------

	void heading_shutdown()
	{
		g_abort = true;

		// Curl aborts via the progress callback, so this returns quickly.
		if (g_worker.joinable())
		{
			g_worker.join();
		}

		if (g_header_texture)
		{
			g_header_texture->Release();
			g_header_texture = nullptr;
		}

		g_header_img_w = 0;
		g_header_img_h = 0;
		g_device       = nullptr;
	}

	// ---------------------------------------------------------------------
	// View
	// ---------------------------------------------------------------------

	void view::heading()
	{
		static bool headerTextureLoaded = false;
		static bool syncTriggered       = false;

		static auto last_attempt = std::chrono::steady_clock::now() - std::chrono::seconds(10);
		auto now                 = std::chrono::steady_clock::now();

		const bool unloading = g_abort || !g_running;

		bool need_load = !headerTextureLoaded || g.window.selected_header_image_changed;
		bool can_retry = std::chrono::duration_cast<std::chrono::seconds>(now - last_attempt).count() >= 2;

		// One-time sync of the server's image list (retried each frame until the worker is free)
		if (!unloading && headerTextureLoaded && !syncTriggered)
		{
			if (StartWorker([] {
				    SyncHeaderImagesJob();
			    }))
			{
				syncTriggered = true;
			}
		}

		if (!unloading && g_device && need_load && can_retry)
		{
			last_attempt = now;

			const std::string selected           = g.window.selected_header_image;
			ID3D11ShaderResourceView* newTexture = LoadHeaderImageFromDisk(selected, g_device);

			if (newTexture)
			{
				if (g_header_texture)
				{
					g_header_texture->Release();
				}

				g_header_texture                       = newTexture;
				headerTextureLoaded                    = true;
				g.window.selected_header_image_changed = false;
			}
			else
			{
				// Not on disk yet: ask the worker to download it in the background.
				// We never block the render thread on the network.
				StartWorker([selected] {
					DownloadHeaderJob(selected);
				});
			}
		}

		const ImVec2 avail = ImGui::GetContentRegionAvail();

		// Fixed height of 120px
		const float header_h = 120.f;

		// Reserve layout space (guarantees panels move down)
		ImGui::Dummy(ImVec2(avail.x, header_h));

		const ImVec2 p_min          = ImGui::GetItemRectMin();
		const ImVec2 p_max          = ImGui::GetItemRectMax();
		const ImVec2 container_size = ImVec2(p_max.x - p_min.x, p_max.y - p_min.y);

		ImDrawList* dl = ImGui::GetWindowDrawList();

		if (g_header_texture && g_header_img_w > 0 && g_header_img_h > 0)
		{
			// Use the actual loaded image dimensions (1:1 scale), centered in the panel
			const float img_w = (float)g_header_img_w;
			const float img_h = (float)g_header_img_h;

			const float offset_x = (container_size.x - img_w) * 0.5f;
			const float offset_y = (container_size.y - img_h) * 0.5f;

			const ImVec2 img_min = ImVec2(p_min.x + offset_x, p_min.y + offset_y);
			const ImVec2 img_max = ImVec2(img_min.x + img_w, img_min.y + img_h);

			dl->AddImage((void*)g_header_texture, img_min, img_max);
		}

		// Welcome text (top-left)
		ImGui::SetCursorScreenPos(ImVec2(p_min.x + 20, p_min.y + 14));
		ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(g.window.text_color));
		if (g_local_player == nullptr || g_local_player->m_player_info == nullptr)
		{
			ImGui::TextUnformatted("Welcome!");
		}
		else
		{
			std::string playerName = g_local_player->m_player_info->m_net_player_data.m_name;
			std::string welcomeMsg = "Welcome, " + playerName + "!";
			ImGui::TextUnformatted(welcomeMsg.c_str());
		}
		ImGui::PopStyleColor();

		// Unload button (top-right)
		const char* unload_label = "UNLOAD";
		ImVec2 unload_ts         = ImGui::CalcTextSize(unload_label);
		ImGui::SetCursorScreenPos(ImVec2(p_max.x - unload_ts.x - 24, p_min.y + 14));

		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.40f, 0.15f, 0.18f, 1.0f));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.55f, 0.20f, 0.24f, 1.0f));
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.65f, 0.24f, 0.28f, 1.0f));
		if (ImGui::Button(unload_label))
		{
			// Only request the unload here. All teardown happens on the main thread.
			g_abort = true; // tell the worker to stop right away
			g_lua_manager->trigger_event<menu_event::MenuUnloaded>();
			g_running = false;
		}
		ImGui::PopStyleColor(3);

		// Restore cursor back to the bottom so the sidebar draws below it
		ImGui::SetCursorScreenPos(ImVec2(p_min.x, p_max.y));
	}
}