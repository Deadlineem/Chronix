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

	// --- HELPER FUNCTIONS ---

	size_t WriteCallback(void* contents, size_t size, size_t nmemb, void* userp)
	{
		((std::vector<unsigned char>*)userp)->insert(((std::vector<unsigned char>*)userp)->end(), (unsigned char*)contents, (unsigned char*)contents + size * nmemb);
		return size * nmemb;
	}

	// Base string write callback for downloading HTML/text (for the directory index)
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

	// Downloads a file from URL into memory. Returns true if successful.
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

	// Background worker to fetch the directory index and download all headers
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

		// Parse the HTML directory listing for "headerX.png"
		size_t pos = 0;
		while ((pos = index_html.find("header", pos)) != std::string::npos)
		{
			size_t end_pos = index_html.find(".png", pos);
			if (end_pos != std::string::npos && end_pos - pos < 20) // Prevent out-of-bounds reads
			{
				std::string filename = index_html.substr(pos, (end_pos + 4) - pos);

				// Verify it's just the filename (e.g., "header1.png") and not a random HTML string
				if (filename.find(' ') == std::string::npos && filename.find('<') == std::string::npos)
				{
					std::filesystem::path local_path = GetHeaderImagePath(filename);

					// If the file doesn't exist locally, download it and save it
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
			pos += 6; // Move past "header"
		}
	}

	// Loads an image from memory into a DirectX texture
	ID3D11ShaderResourceView* CreateTextureFromMemory(const std::vector<unsigned char>& buffer, ID3D11Device* device)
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

		return textureView;
	}

	// The main image loader: Checks local disk first, then falls back to downloading
	ID3D11ShaderResourceView* LoadHeaderImage(const std::string& filename, ID3D11Device* device)
	{
		std::filesystem::path local_path = GetHeaderImagePath(filename);
		std::vector<unsigned char> buffer;

		// 1. Try loading from disk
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

		// 2. If not on disk, fetch from server and save it locally
		buffer.clear();
		if (DownloadToMemory("https://kaos.bot.nu/images/header/" + filename, buffer))
		{
			// Save to disk for next time (or for user modification)
			std::ofstream outfile(local_path, std::ios::binary);
			outfile.write(reinterpret_cast<const char*>(buffer.data()), buffer.size());
			outfile.close();

			return CreateTextureFromMemory(buffer, device);
		}

		return nullptr;
	}

	// --- MAIN VIEW ---
	void view::heading()
	{
		static bool headerTextureLoaded                = false;
		static ID3D11ShaderResourceView* headerTexture = nullptr;
		static bool syncTriggered                      = false;

		// Retry timer setup (2 seconds)
		static auto last_attempt = std::chrono::steady_clock::now() - std::chrono::seconds(10);
		auto now                 = std::chrono::steady_clock::now();

		bool need_load = !headerTextureLoaded || g.window.selected_header_image_changed;
		bool can_retry = std::chrono::duration_cast<std::chrono::seconds>(now - last_attempt).count() >= 2;

		// 1. Trigger the background sync exactly once after the menu successfully loads
		if (headerTextureLoaded && !syncTriggered)
		{
			syncTriggered = true;
			std::thread(SyncHeaderImagesFromServer).detach();
		}

		// 2. Load the currently selected header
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

		// 3. Render the UI
		if (headerTexture)
		{
			ImGui::SetNextWindowSize({315.f * g.window.gui_scale, 120.f * g.window.gui_scale});
			ImGui::SetNextWindowPos({10.f, 10.f});
			ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
			if (ImGui::Begin("menu_heading", nullptr, window_flags | ImGuiWindowFlags_NoScrollbar))
			{
				ImGui::PopStyleVar();

				ImVec2 imgSize = ImGui::GetContentRegionAvail();
				ImGui::GetWindowDrawList()->AddImage((void*)headerTexture,
				    ImGui::GetWindowPos(),
				    ImVec2(ImGui::GetWindowPos().x + imgSize.x, ImGui::GetWindowPos().y + imgSize.y));

				ImGui::BeginGroup();
				ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.259f, 0.910f, 0.173f, 1.f));
				if (g_local_player == nullptr || g_local_player->m_player_info == nullptr)
				{
					if (components::header_button("Welcome!", 112.5f, 2.f, ""))
					{
					}
				}
				else
				{
					std::string playerName     = g_local_player->m_player_info->m_net_player_data.m_name;
					std::string welcomeMessage = "Welcome, " + playerName + "!";
					if (components::header_button(welcomeMessage.c_str(), 50.f, 2.f, ""))
					{
					}
				}
				ImGui::PopStyleColor();
				ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.69f, 0.29f, 0.29f, 1.00f));
				if (components::header_button("Unload", 235.f, 85.f, "Unload Chronix from GTA (May cause Instability/Crashing)"))
				{
					g_lua_manager->trigger_event<menu_event::MenuUnloaded>();
					g_running = false;
				}
				ImGui::PopStyleColor();
				ImGui::PopStyleVar();
				ImGui::EndGroup();
			}
			ImGui::End();
		}
		else
		{
			// Fallback content while loading, or if it fails completely
			ImGui::SetNextWindowSize({315.f * g.window.gui_scale, 80.f * g.window.gui_scale});
			ImGui::SetNextWindowPos({10.f, 10.f});
			if (ImGui::Begin("menu_heading", nullptr, window_flags | ImGuiWindowFlags_NoScrollbar))
			{
				ImGui::BeginGroup();
				ImGui::Text("~Chronix~");
				ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.259f, 0.910f, 0.173f, 1.f));
				if (g_local_player == nullptr || g_local_player->m_player_info == nullptr)
				{
					ImGui::Text("Welcome!");
				}
				else
				{
					ImGui::Text("Welcome, %s!", g_local_player->m_player_info->m_net_player_data.m_name);
				}
				ImGui::PopStyleColor();
				ImGui::EndGroup();

				ImGui::SameLine();
				ImGui::SetCursorPos({(307.5f * g.window.gui_scale) - ImGui::CalcTextSize("UNLOAD"_T.data()).x
				        - ImGui::GetStyle().ItemSpacing.x,
				    ImGui::GetStyle().WindowPadding.y / 2 + ImGui::GetStyle().ItemSpacing.y + (ImGui::CalcTextSize("W").y / 2)});
				ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.69f, 0.29f, 0.29f, 1.00f));
				if (components::nav_button("UNLOAD"_T))
				{
					g_lua_manager->trigger_event<menu_event::MenuUnloaded>();
					g_running = false;
				}
				ImGui::PopStyleColor();
			}
			ImGui::End();
		}
	}
}