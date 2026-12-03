#include "gui/components/components.hpp"
#include "lua/lua_manager.hpp"
#include "renderer/renderer.hpp"
#include "views/view.hpp"

#include <comdef.h>
#include <curl/curl.h>
#include <d3d11.h>
#include <filesystem>
#include <imgui.h>
#include <iostream>
#include <string>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <chrono>
#include <fstream>
#include <random>
#include <thread>

namespace big
{
	ID3D11Device* g_device = nullptr;

	// Static variables to hold the actual dimensions of the loaded header image
	static int g_header_img_w = 0;
	static int g_header_img_h = 0;

	size_t WriteCallback(void* contents, size_t size, size_t nmemb, void* userp)
	{
		((std::vector<unsigned char>*)userp)->insert(((std::vector<unsigned char>*)userp)->end(), (unsigned char*)contents, (unsigned char*)contents + size * nmemb);
		return size * nmemb;
	}

	size_t WriteStringCallback(void* contents, size_t size, size_t nmemb, void* userp)
	{
		((std::string*)userp)->append((char*)contents, size * nmemb);
		return size * nmemb;
	}

	std::filesystem::path GetHeaderImagePath(const std::string& filename)
	{
		const char* appdata = std::getenv("APPDATA");
		std::filesystem::path path = (appdata ? std::filesystem::path(appdata) : std::filesystem::current_path()) / "Chronix" / "images" / "header";
		std::filesystem::create_directories(path);
		return path / filename;
	}

	bool DownloadToMemory(const std::string& url, std::vector<unsigned char>& out_buffer)
	{
		CURL* curl = curl_easy_init();
		if (!curl)
		{
			return false;
		}

		curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
		curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
		curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
		curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
		curl_easy_setopt(curl, CURLOPT_WRITEDATA, &out_buffer);
		curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
		curl_easy_setopt(curl, CURLOPT_USERAGENT, "Chronix/1.0");
		curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);

		CURLcode res   = curl_easy_perform(curl);
		long http_code = 0;
		curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
		curl_easy_cleanup(curl);

		return (res == CURLE_OK && http_code == 200 && !out_buffer.empty());
	}

	void SyncHeaderImagesFromServer()
	{
		std::string index_html;
		CURL* curl = curl_easy_init();
		if (!curl)
		{
			return;
		}

		curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
		curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
		curl_easy_setopt(curl, CURLOPT_URL, "https://kaos.bot.nu/images/header/");
		curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteStringCallback);
		curl_easy_setopt(curl, CURLOPT_WRITEDATA, &index_html);
		curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
		curl_easy_setopt(curl, CURLOPT_USERAGENT, "Chronix/1.0");
		curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);

		CURLcode res = curl_easy_perform(curl);
		curl_easy_cleanup(curl);

		if (res != CURLE_OK || index_html.empty())
		{
			return;
		}

		size_t pos = 0;
		while ((pos = index_html.find("header", pos)) != std::string::npos)
		{
			size_t end_pos = index_html.find(".png", pos);
			if (end_pos != std::string::npos && end_pos - pos < 20)
			{
				std::string filename = index_html.substr(pos, (end_pos + 4) - pos);
				if (filename.find(' ') == std::string::npos && filename.find('<') == std::string::npos)
				{
					std::filesystem::path local_path = GetHeaderImagePath(filename);
					if (!std::filesystem::exists(local_path))
					{
						std::vector<unsigned char> buffer;
						if (DownloadToMemory("https://kaos.bot.nu/images/header/" + filename, buffer))
						{
							std::ofstream outfile(local_path, std::ios::binary);
							outfile.write(reinterpret_cast<const char*>(buffer.data()), buffer.size());
							outfile.close();
						}
					}
				}
			}
			pos += 6;
		}
	}

	ID3D11ShaderResourceView* CreateTextureFromMemory(const std::vector<unsigned char>& buffer, ID3D11Device* device)
	{
		int width, height, channels;
		unsigned char* image_data = stbi_load_from_memory(buffer.data(), (int)buffer.size(), &width, &height, &channels, 4);
		if (!image_data)
		{
			return nullptr;
		}

		// Save the exact image dimensions for the renderer
		g_header_img_w = width;
		g_header_img_h = height;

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

		return FAILED(hr) ? nullptr : textureView;
	}

	ID3D11ShaderResourceView* LoadHeaderImage(const std::string& filename, ID3D11Device* device)
	{
		std::filesystem::path local_path = GetHeaderImagePath(filename);
		std::vector<unsigned char> buffer;

		if (std::filesystem::exists(local_path))
		{
			std::ifstream file(local_path, std::ios::binary | std::ios::ate);
			if (file.is_open())
			{
				std::streamsize size = file.tellg();
				file.seekg(0, std::ios::beg);
				buffer.resize(size);
				if (file.read(reinterpret_cast<char*>(buffer.data()), size))
				{
					return CreateTextureFromMemory(buffer, device);
				}
			}
		}

		buffer.clear();
		if (DownloadToMemory("https://kaos.bot.nu/images/header/" + filename, buffer))
		{
			std::ofstream outfile(local_path, std::ios::binary);
			outfile.write(reinterpret_cast<const char*>(buffer.data()), buffer.size());
			outfile.close();
			return CreateTextureFromMemory(buffer, device);
		}

		return nullptr;
	}

	void view::heading()
	{
		static bool headerTextureLoaded                = false;
		static ID3D11ShaderResourceView* headerTexture = nullptr;
		static bool syncTriggered                      = false;

		static auto last_attempt = std::chrono::steady_clock::now() - std::chrono::seconds(10);
		auto now                 = std::chrono::steady_clock::now();

		bool need_load = !headerTextureLoaded || g.window.selected_header_image_changed;
		bool can_retry = std::chrono::duration_cast<std::chrono::seconds>(now - last_attempt).count() >= 2;

		if (headerTextureLoaded && !syncTriggered)
		{
			syncTriggered = true;
			std::thread(SyncHeaderImagesFromServer).detach();
		}

		if (g_device && need_load && can_retry)
		{
			last_attempt = now;
			if (headerTexture)
			{
				headerTexture->Release();
				headerTexture = nullptr;
			}

			headerTexture = LoadHeaderImage(g.window.selected_header_image, g_device);
			if (headerTexture)
			{
				headerTextureLoaded                    = true;
				g.window.selected_header_image_changed = false;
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

		// REMOVED the AddRectFilled background so the header sits flush against the window edge.
		// If you want a fallback color behind the image, you can re-add it here.

		if (headerTexture && g_header_img_w > 0 && g_header_img_h > 0)
		{
			// Use the actual loaded image dimensions (1:1 scale)
			const float img_w = (float)g_header_img_w;
			const float img_h = (float)g_header_img_h;

			// Center it perfectly inside the panel
			const float offset_x = (container_size.x - img_w) * 0.5f;
			const float offset_y = (container_size.y - img_h) * 0.5f;

			const ImVec2 img_min = ImVec2(p_min.x + offset_x, p_min.y + offset_y);
			const ImVec2 img_max = ImVec2(img_min.x + img_w, img_min.y + img_h);

			// Removed the corner rounding (0.0f) to match the edge-to-edge requirement
			dl->AddImage((void*)headerTexture, img_min, img_max);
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
			g_lua_manager->trigger_event<menu_event::MenuUnloaded>();
			g_running = false;
		}
		ImGui::PopStyleColor(3);

		// Restore cursor back to the bottom so the sidebar draws below it
		ImGui::SetCursorScreenPos(ImVec2(p_min.x, p_max.y));
	}
}