#include "AnisetteDataManager.h"
#include <sstream>
#include <filesystem>
#include "Error.hpp"
#include "ServerError.hpp"

#include <map>
#include <mutex>
#include <set>
#include <ctime>
#include <cstdlib>
#include <cstring>
#include <cctype>

#include "AnisetteData.h"
#include "AltServerApp.h"
#include "AnisetteV3.h"

#define odslog(msg) { std::stringstream ss; ss << msg << std::endl; OutputDebugStringA(ss.str().c_str()); }

AnisetteDataManager* AnisetteDataManager::_instance = nullptr;

AnisetteDataManager* AnisetteDataManager::instance()
{
	if (_instance == 0)
	{
		_instance = new AnisetteDataManager();
	}

	return _instance;
}

AnisetteDataManager::AnisetteDataManager() : loadedDependencies(false)
{
}

AnisetteDataManager::~AnisetteDataManager()
{
}

bool AnisetteDataManager::LoadiCloudDependencies()
{
	return true;
}

bool AnisetteDataManager::LoadDependencies()
{
	return true;
}

#include <cpprest/json.h>

using namespace web;                        // Common features like URIs.
using namespace web::http;                  // Common HTTP functionality
using namespace web::http::client;          // HTTP client features

std::string GetAnisetteURL() {
	const char *server = getenv("ALTSERVER_ANISETTE_SERVER");
	if (server && strlen(server) > 0) {
		return server;
	}
	// Provides Mac anisette (README-NG, Fix 5) and speaks anisette v3 (Fix 8).
	return U("https://new.ani.sidestore.io");
}

// Apple rejects any gsa.apple.com request whose X-Mme-Client-Info (aka
// "client info" / device description) header contains the substring
// "com.apple.dt.Xcode" with a 503. Replace every occurrence with
// "com.apple.akd" so no AnisetteData built from this manager ever leaks
// that string to Apple, regardless of what the anisette server returns.
std::string SanitizeClientInfo(const std::string& clientInfo)
{
	static const std::string needle = "com.apple.dt.Xcode";
	static const std::string replacement = "com.apple.akd";

	std::string result = clientInfo;
	size_t pos = 0;
	while ((pos = result.find(needle, pos)) != std::string::npos)
	{
		result.replace(pos, needle.length(), replacement);
		pos += replacement.length();
	}

	return result;
}

// Client info sent to Apple as X-Mme-Client-Info (and handed to AltStore with the anisette data).
// Default: the anisette server's own value. Since 2026-10-21 Apple accepts only a client info that
// matches the platform the anisette data was provisioned as, and only Mac anisette at the 2FA/apptokens
// steps (README-NG, Fix 5). ALTSERVER_CLIENT_INFO overrides it: "windows" selects the Windows AuthKit
// identity AltServer for Windows uses, any other non-empty value is sent as is. Any value still goes
// through SanitizeClientInfo, because gsa.apple.com rejects every client info containing com.apple.dt.Xcode.
std::string FilterClientInfo(const std::string& serverClientInfo)
{
	std::string clientInfo = serverClientInfo;
	const char* envClientInfo = getenv("ALTSERVER_CLIENT_INFO");
	if (envClientInfo && strlen(envClientInfo) > 0)
	{
		std::string value(envClientInfo);
		if (value == "windows")
		{
			clientInfo = "<PC> <Windows;6.2(0,0);9200> <com.apple.AuthKit/1 (com.apple.iTunes/12.12.4.1)>";
		}
		else if (value != "anisette" && value != "original")
		{
			clientInfo = value;
		}
	}

	std::string sanitizedClientInfo = SanitizeClientInfo(clientInfo);
	odslog("Sanitized client info: " << sanitizedClientInfo);
	return sanitizedClientInfo;
}

// ALTSERVER_ANISETTE_PROTOCOL: "v3", "v1", or "auto" (the default), which uses v3 when the server answers
// /v3/client_info. v3 keeps one provisioned identity on this computer; v1 takes whatever identity the
// server hands out, which for some servers (new.ani.sidestore.io) is a new one on every request.
bool UsesAnisetteV3(const std::string& serverURL)
{
	const char* value = getenv("ALTSERVER_ANISETTE_PROTOCOL");
	std::string protocol = (value != nullptr && strlen(value) > 0) ? value : "auto";

	if (protocol == "v3" || protocol == "v1")
	{
		return protocol == "v3";
	}

	if (protocol != "auto")
	{
		odslog("Unknown ALTSERVER_ANISETTE_PROTOCOL value " << protocol << ", using auto.");
	}

	static std::mutex mutex;
	static std::map<std::string, bool> supportsV3;

	std::lock_guard<std::mutex> lock(mutex);
	if (supportsV3.count(serverURL) == 0)
	{
		supportsV3[serverURL] = AnisetteV3::IsSupported(serverURL);
		odslog("Anisette server " << serverURL << ": using " << (supportsV3[serverURL] ? "v3" : "v1") << " (auto).");
	}

	return supportsV3[serverURL];
}

std::shared_ptr<AnisetteData> AnisetteDataManager::FetchAnisetteData()
{
	std::string serverURL = GetAnisetteURL();
	if (UsesAnisetteV3(serverURL))
	{
		auto anisetteData = AnisetteV3::FetchAnisetteData(serverURL, FilterClientInfo);
		odslog(*anisetteData);
		return anisetteData;
	}

	auto client = web::http::client::http_client(serverURL);
	http_request request(methods::GET);
	
	std::map<utility::string_t, utility::string_t> headers = {
		{"User-Agent", "Xcode"},
	};

	for (auto& pair : headers)
	{
		if (request.headers().has(pair.first))
		{
			request.headers().remove(pair.first);
		}

		request.headers().add(pair.first, pair.second);
	}

	std::shared_ptr<AnisetteData> anisetteData = NULL;

	auto task = client.request(request)
		.then([=](http_response response)
			{
				return response.content_ready();
			})
		.then([=](http_response response)
			{
				odslog("Received response status code: " << response.status_code());
				return response.extract_json();
			})
		.then([&anisetteData](pplx::task<json::value> previousTask)
			{
				// The values are anisette secrets (machine ID, one-time password), so they stay out of the log.
				json::value jsonVal = previousTask.get();

				// X-Apple-I-Client-Time is UTC, for example 2026-09-26T12:34:56Z. Some anisette servers add
				// fractional seconds or leave out the Z; both name the same UTC instant. Any other value,
				// including a numeric UTC offset that timegm() would ignore, is rejected: it would
				// otherwise be sent to Apple as a wrong client time.
				std::string clientTime = jsonVal.at("X-Apple-I-Client-Time").as_string();
				struct tm tm = { 0 };
				const char* tail = strptime(clientTime.c_str(), "%Y-%m-%dT%H:%M:%S", &tm);
				if (tail != NULL && *tail == '.')
				{
					do
					{
						tail++;
					} while (isdigit((unsigned char)*tail));
				}

				if (tail == NULL || (*tail != '\0' && strcmp(tail, "Z") != 0))
				{
					odslog("Invalid X-Apple-I-Client-Time from the anisette server: " << clientTime);
					throw ServerError(ServerErrorCode::InvalidAnisetteData, {
						{ LocalizedFailureErrorKey, "The anisette server returned an X-Apple-I-Client-Time that is not a UTC time of the form YYYY-MM-DDTHH:MM:SSZ: " + clientTime }
					});
				}

				unsigned long ts = timegm(&tm); // X-Apple-I-Client-Time is UTC; mktime() would read it as local time
				struct timeval tv = { 0 };
				tv.tv_sec = ts;
				tv.tv_usec = 0;

				std::string sanitizedClientInfo = FilterClientInfo(jsonVal.at("X-MMe-Client-Info").as_string());

				anisetteData = std::make_shared<AnisetteData>(
					jsonVal.at("X-Apple-I-MD-M").as_string(),
					jsonVal.at("X-Apple-I-MD").as_string(),
					jsonVal.at("X-Apple-I-MD-LU").as_string(),
					std::atoi(jsonVal.at("X-Apple-I-MD-RINFO").as_string().c_str()),
					jsonVal.at("X-Mme-Device-Id").as_string(),
					AnisetteV3::SerialNumber(jsonVal.at("X-Apple-I-SRL-NO").as_string()),
					sanitizedClientInfo,
					tv,
					jsonVal.at("X-Apple-Locale").as_string(),
					jsonVal.at("X-Apple-I-TimeZone").as_string());
				
				//IterateJSONValue();
			});
	
	task.wait();

	odslog(*anisetteData);

	return anisetteData;
}

bool AnisetteDataManager::ReprovisionDevice(std::function<void(void)> provisionCallback)
{
#if !SPOOF_MAC
	provisionCallback();
	return true;
#else
	std::string adiDirectoryPath = "C:\\ProgramData\\Apple Computer\\iTunes\\adi";

	/* Start Provisioning */

	// Move iCloud's ADI files (so we don't mess with them).
	for (const auto& entry : fs::directory_iterator(adiDirectoryPath))
	{
		if (entry.path().extension() == ".pb")
		{
			fs::path backupPath = entry.path();
			backupPath += ".icloud";

			fs::rename(entry.path(), backupPath);
		}
	}

	// Copy existing AltServer .pb files into original location to reuse the MID.
	for (const auto& entry : fs::directory_iterator(adiDirectoryPath))
	{
		if (entry.path().extension() == ".altserver")
		{
			fs::path path = entry.path();
			path.replace_extension();

			fs::rename(entry.path(), path);
		}
	}

	auto cleanUp = [adiDirectoryPath]() {
		/* Finish Provisioning */

		// Backup AltServer ADI files.
		for (const auto& entry : fs::directory_iterator(adiDirectoryPath))
		{
			// Backup AltStore file
			if (entry.path().extension() == ".pb")
			{
				fs::path backupPath = entry.path();
				backupPath += ".altserver";

				fs::rename(entry.path(), backupPath);
			}
		}

		// Copy iCloud ADI files back to original location.
		for (const auto& entry : fs::directory_iterator(adiDirectoryPath))
		{
			if (entry.path().extension() == ".icloud")
			{
				// Move backup file to original location
				fs::path path = entry.path();
				path.replace_extension();

				fs::rename(entry.path(), path);

				odslog("Copying iCloud file from: " << entry.path().string() << " to: " << path.string());
			}
		}
	};

	// Calling CopyAnisetteData implicitly generates new anisette data,
	// using the new client info string we injected.
	ObjcObject* error = NULL;
	ObjcObject* anisetteDictionary = (ObjcObject*)CopyAnisetteData(NULL, 0x1, &error);

	try
	{
		if (anisetteDictionary == NULL)
		{
			odslog("Reprovision Error:" << ((ObjcObject*)error)->description());

			ObjcObject* localizedDescription = (ObjcObject*)((id(*)(id, SEL))objc_msgSend)(error, sel_registerName("localizedDescription"));
			if (localizedDescription)
			{
				int errorCode = ((int(*)(id, SEL))objc_msgSend)(error, sel_registerName("code"));
				throw LocalizedError(errorCode, localizedDescription->description());
			}
			else
			{
				throw ServerError(ServerErrorCode::InvalidAnisetteData);
			}
		}

		odslog("Reprovisioned Anisette:" << anisetteDictionary->description());

		AltServerApp::instance()->setReprovisionedDevice(true);

		// Call callback while machine is provisioned for AltServer.
		provisionCallback();
	}
	catch (std::exception &exception)
	{
		cleanUp();

		throw;
	}

	cleanUp();

	return true;
#endif
}

bool AnisetteDataManager::ResetProvisioning()
{
	std::string adiDirectoryPath = "C:\\ProgramData\\Apple Computer\\iTunes\\adi";

	// Remove existing AltServer .pb files so we can create new ones next time we provision this device.
	for (const auto& entry : fs::directory_iterator(adiDirectoryPath))
	{
		if (entry.path().extension() == ".altserver")
		{
			fs::remove(entry.path());
		}
	}

	return true;
}