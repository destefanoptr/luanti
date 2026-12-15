// Luanti
// SPDX-License-Identifier: LGPL-2.1-or-later

#include "spotify.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <memory>
#include <sstream>
#include <vector>

#if defined(__linux__)
#include <sys/wait.h>
#endif

#include <IImage.h>
#include <IFileSystem.h>
#include <IReadFile.h>
#include <IVideoDriver.h>
#include <json/json.h>

#include "client/client.h"
#include "client/texturesource.h"
#include "convert_json.h"
#include "filesys.h"
#include "log.h"
#include "porting.h"
#include "renderingengine.h"
#include "settings.h"
#include "util/base64.h"
#include "util/hashing.h"
#include "util/string.h"

namespace {

const char *SPOTIFY_AUTH_URL = "https://accounts.spotify.com/authorize";
const char *SPOTIFY_TOKEN_URL = "https://accounts.spotify.com/api/token";
const char *SPOTIFY_API_BASE = "https://api.spotify.com/v1";
const char *SPOTIFY_REDIRECT_URI = "http://127.0.0.1:8888/callback";
const char *SPOTIFY_SCOPE =
		"user-read-playback-state user-modify-playback-state";
const char *SPOTIFY_COVER_TEXTURE = "spotify_cover";

std::string base64UrlEncode(std::string_view data)
{
	std::string out = base64_encode(data);
	for (char &c : out) {
		if (c == '+')
			c = '-';
		else if (c == '/')
			c = '_';
	}
	while (!out.empty() && out.back() == '=')
		out.pop_back();
	return out;
}

std::string randomBase64Url(size_t byte_count)
{
	std::string bytes(byte_count, '\0');
	if (!porting::secure_rand_fill_buf(bytes.data(), bytes.size())) {
		for (char &c : bytes)
			c = (char)(std::rand() & 0xff);
	}
	return base64UrlEncode(bytes);
}

bool parseJson(const std::string &data, Json::Value &out)
{
	if (data.empty())
		return false;
	Json::CharReaderBuilder builder;
	std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
	std::string errors;
	return reader->parse(data.data(), data.data() + data.size(), &out,
			&errors);
}

std::string extractSpotifyError(const HTTPFetchResult &res)
{
	Json::Value root;
	if (parseJson(res.data, root) && root.isObject()) {
		const Json::Value &err = root["error"];
		if (err.isObject()) {
			if (err["message"].isString())
				return err["message"].asString();
		} else if (err.isString()) {
			std::string msg = err.asString();
			if (root["error_description"].isString()) {
				std::string desc = root["error_description"].asString();
				if (!desc.empty())
					msg += ": " + desc;
			}
			return msg;
		}
	}
	if (!res.succeeded)
		return res.error.empty() ? "network error" : res.error;
	return "HTTP " + std::to_string(res.response_code);
}

std::string extractRedirectParam(const std::string &text,
		const std::string &key)
{
	const std::string needle = key + "=";
	size_t pos = 0;
	while ((pos = text.find(needle, pos)) != std::string::npos) {
		if (pos == 0 || text[pos - 1] == '?' || text[pos - 1] == '&' ||
				text[pos - 1] == '#') {
			size_t start = pos + needle.size();
			size_t end = text.find_first_of("&# \t\r\n\"'", start);
			if (end == std::string::npos)
				end = text.size();
			return urldecode(text.substr(start, end - start));
		}
		pos += needle.size();
	}
	return "";
}

std::string pickImageUrl(const Json::Value &images)
{
	if (!images.isArray())
		return "";
	std::string best;
	int best_score = 1000000;
	for (Json::ArrayIndex i = 0; i < images.size(); ++i) {
		const Json::Value &img = images[i];
		if (!img.isObject() || !img["url"].isString())
			continue;
		std::string url = img["url"].asString();
		if (url.empty())
			continue;
		int width = img["width"].isInt() ? img["width"].asInt() : 0;
		int score = std::abs((width > 0 ? width : 300) - 300);
		if (best.empty() || score < best_score) {
			best = std::move(url);
			best_score = score;
		}
	}
	return best;
}

#if defined(__linux__)

const char *MPRIS_PREFIX = "org.mpris.MediaPlayer2.";
const char *MPRIS_OBJECT_PATH = "/org/mpris/MediaPlayer2";

bool runMprisCommand(const std::string &args, std::string &out)
{
	out.clear();
	const std::string cmd = "timeout 2 gdbus " + args + " 2>/dev/null";
	FILE *pipe = popen(cmd.c_str(), "r");
	if (!pipe)
		return false;
	char buf[4096];
	while (fgets(buf, sizeof(buf), pipe))
		out += buf;
	int status = pclose(pipe);
	return status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

bool validBusName(const std::string &name)
{
	if (name.empty())
		return false;
	for (char c : name) {
		if (!std::isalnum((unsigned char)c) && c != '.' && c != '_' && c != '-')
			return false;
	}
	return true;
}

std::vector<std::string> listMprisPlayers()
{
	std::vector<std::string> players;
	std::string out;
	if (!runMprisCommand(
			"call --session --dest org.freedesktop.DBus "
			"--object-path /org/freedesktop/DBus "
			"--method org.freedesktop.DBus.ListNames", out))
		return players;

	size_t pos = 0;
	while ((pos = out.find('\'', pos)) != std::string::npos) {
		size_t end = out.find('\'', pos + 1);
		if (end == std::string::npos)
			break;
		std::string name = out.substr(pos + 1, end - pos - 1);
		pos = end + 1;
		if (str_starts_with(name, MPRIS_PREFIX) && validBusName(name))
			players.push_back(std::move(name));
	}
	// Prefer a dedicated Spotify player, then other players (e.g. Firefox).
	std::stable_sort(players.begin(), players.end(),
			[](const std::string &a, const std::string &b) {
				std::string la = lowercase(a), lb = lowercase(b);
				bool sa = la.find("spotify") != std::string::npos;
				bool sb = lb.find("spotify") != std::string::npos;
				return sa && !sb;
			});
	return players;
}

bool parseGvariantQuoted(const std::string &text, size_t &pos,
		std::string &out)
{
	if (pos >= text.size() || text[pos] != '\'')
		return false;
	++pos;
	out.clear();
	while (pos < text.size()) {
		char c = text[pos++];
		if (c == '\'')
			return true;
		if (c == '\\' && pos < text.size()) {
			char e = text[pos++];
			switch (e) {
			case 'n': out += '\n'; break;
			case 't': out += '\t'; break;
			case 'r': out += '\r'; break;
			default: out += e; break;
			}
		} else {
			out += c;
		}
	}
	return false;
}

bool extractGvariantString(const std::string &text, const std::string &key,
		std::string &out)
{
	const std::string needle = "'" + key + "'";
	size_t pos = text.find(needle);
	if (pos == std::string::npos)
		return false;
	pos = text.find('<', pos + needle.size());
	if (pos == std::string::npos)
		return false;
	++pos;
	while (pos < text.size() && std::isspace((unsigned char)text[pos]))
		++pos;
	return parseGvariantQuoted(text, pos, out);
}

bool extractGvariantStringArray(const std::string &text,
		const std::string &key, std::string &out)
{
	const std::string needle = "'" + key + "'";
	size_t pos = text.find(needle);
	if (pos == std::string::npos)
		return false;
	pos = text.find('<', pos + needle.size());
	if (pos == std::string::npos)
		return false;
	++pos;
	while (pos < text.size() && std::isspace((unsigned char)text[pos]))
		++pos;
	if (pos >= text.size() || text[pos] != '[')
		return extractGvariantString(text, key, out);
	++pos;
	out.clear();
	while (pos < text.size()) {
		while (pos < text.size() && std::isspace((unsigned char)text[pos]))
			++pos;
		if (pos >= text.size())
			break;
		if (text[pos] == ']')
			return true;
		if (text[pos] != '\'')
			break;
		std::string item;
		if (!parseGvariantQuoted(text, pos, item))
			break;
		if (!out.empty())
			out += ", ";
		out += item;
	}
	return !out.empty();
}

std::string decodeFileUrlPath(const std::string &url)
{
	std::string path = url.substr(7); // strip "file://"
	if (str_starts_with(path, "localhost/"))
		path = path.substr(9);
	std::string out;
	out.reserve(path.size());
	for (size_t i = 0; i < path.size(); ++i) {
		if (path[i] == '%' && i + 2 < path.size() &&
				std::isxdigit((unsigned char)path[i + 1]) &&
				std::isxdigit((unsigned char)path[i + 2])) {
			auto hex = [](char c) {
				return (c >= '0' && c <= '9') ? c - '0' :
						(std::tolower((unsigned char)c) - 'a' + 10);
			};
			out += (char)((hex(path[i + 1]) << 4) | hex(path[i + 2]));
			i += 2;
		} else {
			out += path[i];
		}
	}
	return out;
}

#endif // __linux__

} // namespace

SpotifyClient::SpotifyClient(Client *client) : m_client(client)
{
	m_api_caller = httpfetch_caller_alloc_secure();
	m_image_caller = httpfetch_caller_alloc_secure();
	m_tsrc = dynamic_cast<IWritableTextureSource *>(
			client->getTextureSource());
	m_client_id = g_settings->get("spotify_client_id");
	loadAuth();
}

SpotifyClient::~SpotifyClient()
{
	if (m_api_caller != 0)
		httpfetch_caller_free(m_api_caller);
	if (m_image_caller != 0)
		httpfetch_caller_free(m_image_caller);
}

std::string SpotifyClient::getAuthPath() const
{
	return porting::path_user + DIR_DELIM + "client" + DIR_DELIM +
			"spotify.json";
}

void SpotifyClient::loadAuth()
{
	std::string data;
	if (!fs::ReadFile(getAuthPath(), data, false))
		return;
	Json::Value root;
	if (!parseJson(data, root) || !root.isObject())
		return;
	if (root["client_id"].isString())
		m_client_id = root["client_id"].asString();
	if (root["access_token"].isString())
		m_access_token = root["access_token"].asString();
	if (root["refresh_token"].isString())
		m_refresh_token = root["refresh_token"].asString();
	if (root["expires_at"].isNumeric())
		m_expires_at = root["expires_at"].asInt64();
	m_connected = !m_refresh_token.empty();
	m_auth_status = m_connected ? "Connected." : "Not connected.";
}

void SpotifyClient::saveAuth() const
{
	Json::Value root(Json::objectValue);
	root["client_id"] = m_client_id;
	root["access_token"] = m_access_token;
	root["refresh_token"] = m_refresh_token;
	root["expires_at"] = (Json::Int64)m_expires_at;

	const std::string dir = porting::path_user + DIR_DELIM + "client";
	fs::CreateAllDirs(dir);
	if (!fs::safeWriteToFile(getAuthPath(), fastWriteJson(root)))
		warningstream << "Spotify: could not save tokens to "
				<< getAuthPath() << std::endl;
}

void SpotifyClient::setClientId(const std::string &client_id)
{
	std::string trimmed(trim(client_id));
	if (trimmed.size() > 256)
		trimmed.resize(256);
	if (trimmed == m_client_id)
		return;
	m_client_id = std::move(trimmed);
	saveAuth();
}

std::string SpotifyClient::getRedirectUri() const
{
	std::string configured = g_settings->get("spotify_redirect_uri");
	return configured.empty() ? std::string(SPOTIFY_REDIRECT_URI) : configured;
}

std::string SpotifyClient::getStatusText() const
{
	return m_auth_status;
}

bool SpotifyClient::beginAuth()
{
	if (m_api_request != ApiRequestKind::None) {
		m_auth_status = "Please wait for the current request to finish.";
		m_auth_changed = true;
		return false;
	}
	if (m_client_id.empty()) {
		m_auth_status = "Enter your Spotify Client ID first.";
		m_auth_changed = true;
		return false;
	}

	m_code_verifier = randomBase64Url(64);
	std::string challenge = base64UrlEncode(
			hashing::sha256(m_code_verifier));
	m_oauth_state = randomBase64Url(16);

	std::ostringstream url;
	url << SPOTIFY_AUTH_URL
		<< "?client_id=" << urlencode(m_client_id)
		<< "&response_type=code"
		<< "&redirect_uri=" << urlencode(getRedirectUri())
		<< "&scope=" << urlencode(SPOTIFY_SCOPE)
		<< "&code_challenge_method=S256"
		<< "&code_challenge=" << urlencode(challenge)
		<< "&state=" << urlencode(m_oauth_state);
	m_auth_url = url.str();
	m_exchanging_code = false;

	if (porting::open_url(m_auth_url)) {
		m_auth_status = "Login page opened. After login, paste the redirected URL or the code below.";
	} else {
		m_auth_status = "Could not open the browser. Open the login URL printed in the console.";
		actionstream << "Spotify login URL: " << m_auth_url << std::endl;
	}
	m_auth_changed = true;
	return true;
}

bool SpotifyClient::completeAuth(const std::string &pasted_raw)
{
	if (m_api_request != ApiRequestKind::None) {
		m_auth_status = "Please wait for the current request to finish.";
		m_auth_changed = true;
		return false;
	}
	if (m_client_id.empty()) {
		m_auth_status = "Enter your Spotify Client ID first.";
		m_auth_changed = true;
		return false;
	}
	if (m_code_verifier.empty()) {
		m_auth_status = "Click Open Spotify login first.";
		m_auth_changed = true;
		return false;
	}

	std::string pasted(trim(pasted_raw));
	if (pasted.empty()) {
		m_auth_status = "Paste the redirected URL or the code.";
		m_auth_changed = true;
		return false;
	}

	std::string error = extractRedirectParam(pasted, "error");
	if (!error.empty()) {
		m_auth_status = "Login denied: " + error;
		m_auth_changed = true;
		return false;
	}

	std::string code = extractRedirectParam(pasted, "code");
	std::string state = extractRedirectParam(pasted, "state");
	if (code.empty()) {
		if (pasted.find("://") != std::string::npos ||
				pasted.find('?') != std::string::npos) {
			m_auth_status = "The URL does not contain a code parameter.";
			m_auth_changed = true;
			return false;
		}
		code = urldecode(pasted);
	}
	if (!state.empty() && !m_oauth_state.empty() &&
			state != m_oauth_state) {
		m_auth_status = "State mismatch. Open the login page again.";
		m_auth_changed = true;
		return false;
	}
	if (code.empty()) {
		m_auth_status = "The code is empty.";
		m_auth_changed = true;
		return false;
	}

	const std::string redirect = getRedirectUri();
	std::string body =
			"grant_type=authorization_code"
			"&code=" + urlencode(code) +
			"&redirect_uri=" + urlencode(redirect) +
			"&client_id=" + urlencode(m_client_id) +
			"&code_verifier=" + urlencode(m_code_verifier);

	HTTPFetchRequest req;
	req.url = SPOTIFY_TOKEN_URL;
	req.method = HTTP_POST;
	req.raw_data = std::move(body);
	req.extra_headers.push_back(
			"Content-Type: application/x-www-form-urlencoded");
	req.extra_headers.push_back("Accept: application/json");
	req.timeout = 15000;
	req.connect_timeout = 5000;
	req.quiet = true;

	startApiRequest(ApiRequestKind::TokenExchange, req);
	m_exchanging_code = true;
	m_auth_status = "Connecting to Spotify...";
	m_auth_changed = true;
	return true;
}

void SpotifyClient::disconnect()
{
	if (m_api_caller != 0)
		httpfetch_caller_free(m_api_caller);
	if (m_image_caller != 0)
		httpfetch_caller_free(m_image_caller);
	m_api_caller = httpfetch_caller_alloc_secure();
	m_image_caller = httpfetch_caller_alloc_secure();

	m_api_request = ApiRequestKind::None;
	m_pending_action = Action::None;
	m_retry_action = Action::None;
	m_retry_fetch = false;
	m_image_request_active = false;
	m_image_request_url.clear();
	m_cover_failed_url.clear();

	m_access_token.clear();
	m_refresh_token.clear();
	m_expires_at = 0;
	m_connected = false;
	m_mpris_available = false;
	m_mpris_bus.clear();
	m_next_mpris_poll_ms = 0;
	m_code_verifier.clear();
	m_oauth_state.clear();
	m_exchanging_code = false;
	m_auth_url.clear();
	m_auth_status = "Disconnected.";
	clearPlayback();
	m_error.clear();
	m_cover_ready_url.clear();
	m_next_poll_ms = 0;
	m_next_refresh_ms = 0;

	saveAuth();
	m_auth_changed = true;
	m_state_changed = true;
}

void SpotifyClient::setMenuActive(bool active)
{
	if (active && !m_menu_active) {
		m_next_poll_ms = 0;
		m_next_refresh_ms = 0;
	}
	m_menu_active = active;
}

void SpotifyClient::onMenuOpened()
{
	m_next_poll_ms = 0;
	m_next_refresh_ms = 0;
}

void SpotifyClient::requestRefresh()
{
	if (!m_connected)
		return;
	m_next_poll_ms = 0;
	m_next_refresh_ms = 0;
}

void SpotifyClient::requestPlayPause()
{
	if (!isConnected()) {
		setError("Open Spotify desktop or open.spotify.com in a browser on this PC, or connect an account first.");
		return;
	}
	m_pending_action = m_is_playing ? Action::Pause : Action::Play;
}

void SpotifyClient::requestNext()
{
	if (!isConnected()) {
		setError("Open Spotify desktop or open.spotify.com in a browser on this PC, or connect an account first.");
		return;
	}
	m_pending_action = Action::Next;
}

void SpotifyClient::requestPrevious()
{
	if (!isConnected()) {
		setError("Open Spotify desktop or open.spotify.com in a browser on this PC, or connect an account first.");
		return;
	}
	m_pending_action = Action::Previous;
}

bool SpotifyClient::isCoverReady() const
{
	return m_has_playback && !m_cover_url.empty() &&
			m_cover_url == m_cover_ready_url;
}

std::string SpotifyClient::getPlaybackStatus() const
{
	if (!m_error.empty())
		return m_error;
	if (!m_has_playback)
		return "Nothing playing";
	std::string status = m_is_playing ? "Playing" : "Paused";
	if (!m_device_name.empty())
		status += " - " + m_device_name;
	return status;
}

bool SpotifyClient::consumeStateChanged()
{
	bool value = m_state_changed;
	m_state_changed = false;
	return value;
}

bool SpotifyClient::consumeAuthChanged()
{
	bool value = m_auth_changed;
	m_auth_changed = false;
	return value;
}

bool SpotifyClient::needRefresh() const
{
	if (m_access_token.empty())
		return true;
	if (m_expires_at <= 0)
		return true;
	return (int64_t)std::time(nullptr) + 60 >= m_expires_at;
}

void SpotifyClient::clearPlayback()
{
	if (m_has_playback || m_is_playing || !m_title.empty() ||
			!m_artist.empty() || !m_album.empty() ||
			!m_cover_url.empty() || !m_device_name.empty())
		m_state_changed = true;
	m_has_playback = false;
	m_is_playing = false;
	m_title.clear();
	m_artist.clear();
	m_album.clear();
	m_device_name.clear();
	m_cover_url.clear();
}

void SpotifyClient::setError(const std::string &error)
{
	if (m_error != error) {
		m_error = error;
		m_state_changed = true;
	}
	m_error_until_ms = porting::getTimeMs() + 5000;
}

HTTPFetchRequest SpotifyClient::makeApiRequest(HttpMethod method,
		const std::string &path) const
{
	HTTPFetchRequest req;
	req.url = std::string(SPOTIFY_API_BASE) + path;
	req.method = method;
	req.timeout = 10000;
	req.connect_timeout = 5000;
	req.quiet = true;
	req.extra_headers.push_back("Authorization: Bearer " + m_access_token);
	req.extra_headers.push_back("Accept: application/json");
	return req;
}

void SpotifyClient::startApiRequest(ApiRequestKind kind,
		const HTTPFetchRequest &req)
{
	HTTPFetchRequest request = req;
	request.caller = m_api_caller;
	m_api_request = kind;
	httpfetch_async(request);
}

void SpotifyClient::startGetPlayer()
{
	if (!m_connected || m_api_request != ApiRequestKind::None)
		return;
	if (needRefresh()) {
		m_retry_fetch = true;
		startTokenRefresh();
		return;
	}
	startApiRequest(ApiRequestKind::GetPlayer,
			makeApiRequest(HTTP_GET, "/me/player"));
}

void SpotifyClient::startAction(Action action)
{
	if (!m_connected) {
		setError("Connect Spotify first.");
		return;
	}
	if (m_api_request != ApiRequestKind::None)
		return;
	if (needRefresh()) {
		m_retry_action = action;
		startTokenRefresh();
		return;
	}

	ApiRequestKind kind = ApiRequestKind::None;
	HTTPFetchRequest req;
	switch (action) {
	case Action::Play:
		kind = ApiRequestKind::ActionPlay;
		req = makeApiRequest(HTTP_PUT, "/me/player/play");
		break;
	case Action::Pause:
		kind = ApiRequestKind::ActionPause;
		req = makeApiRequest(HTTP_PUT, "/me/player/pause");
		break;
	case Action::Next:
		kind = ApiRequestKind::ActionNext;
		req = makeApiRequest(HTTP_POST, "/me/player/next");
		break;
	case Action::Previous:
		kind = ApiRequestKind::ActionPrev;
		req = makeApiRequest(HTTP_POST, "/me/player/previous");
		break;
	default:
		return;
	}

	startApiRequest(kind, req);

	// Quick visual feedback; the next poll corrects it if the request failed.
	if (action == Action::Play && m_has_playback && !m_is_playing) {
		m_is_playing = true;
		m_state_changed = true;
	} else if (action == Action::Pause && m_is_playing) {
		m_is_playing = false;
		m_state_changed = true;
	}
}

void SpotifyClient::startTokenRefresh()
{
	if (m_api_request != ApiRequestKind::None)
		return;
	if (m_refresh_token.empty()) {
		m_access_token.clear();
		m_expires_at = 0;
		m_connected = false;
		m_auth_status = "Spotify session expired. Connect again.";
		m_auth_changed = true;
		m_state_changed = true;
		m_retry_fetch = false;
		m_retry_action = Action::None;
		saveAuth();
		return;
	}
	const std::string body =
			"grant_type=refresh_token"
			"&refresh_token=" + urlencode(m_refresh_token) +
			"&client_id=" + urlencode(m_client_id);

	HTTPFetchRequest req;
	req.url = SPOTIFY_TOKEN_URL;
	req.method = HTTP_POST;
	req.raw_data = body;
	req.extra_headers.push_back(
			"Content-Type: application/x-www-form-urlencoded");
	req.extra_headers.push_back("Accept: application/json");
	req.timeout = 10000;
	req.connect_timeout = 5000;
	req.quiet = true;

	startApiRequest(ApiRequestKind::TokenRefresh, req);
}

void SpotifyClient::startImageDownload(const std::string &url)
{
	if (m_image_request_active || url.empty())
		return;
	HTTPFetchRequest req;
	req.url = url;
	req.method = HTTP_GET;
	req.timeout = 15000;
	req.connect_timeout = 5000;
	req.quiet = true;
	req.caller = m_image_caller;
	m_image_request_active = true;
	m_image_request_url = url;
	httpfetch_async(req);
}

void SpotifyClient::pollApi()
{
	if (m_api_request == ApiRequestKind::None)
		return;
	HTTPFetchResult res;
	if (!httpfetch_async_get(m_api_caller, res))
		return;
	ApiRequestKind kind = m_api_request;
	m_api_request = ApiRequestKind::None;
	handleApiResult(kind, res);
}

void SpotifyClient::pollImage()
{
	if (!m_image_request_active)
		return;
	HTTPFetchResult res;
	if (!httpfetch_async_get(m_image_caller, res))
		return;
	handleImageResult(res);
}

void SpotifyClient::update()
{
	pollImage();
	pollApi();

	if (!m_menu_active)
		return;

	const u64 now = porting::getTimeMs();

	if (m_api_request == ApiRequestKind::None &&
			m_pending_action != Action::None) {
		Action action = m_pending_action;
		m_pending_action = Action::None;
		if (m_connected)
			startAction(action);
		else if (m_mpris_available)
			runMprisAction(action);
		else
			setError("Open Spotify desktop or open.spotify.com in a browser on this PC, or connect an account first.");
	}

	if (m_connected && m_api_request == ApiRequestKind::None &&
			m_pending_action == Action::None) {
		if (needRefresh()) {
			if (now >= m_next_refresh_ms) {
				m_retry_fetch = true;
				m_next_refresh_ms = now + 10000;
				startTokenRefresh();
			}
		} else if (now >= m_next_poll_ms) {
			startGetPlayer();
		}
	}

#if defined(__linux__)
	if (!m_connected && m_api_request == ApiRequestKind::None &&
			now >= m_next_mpris_poll_ms) {
		pollMpris();
	}
#endif

	if (m_has_playback && !m_cover_url.empty() &&
			m_cover_url != m_cover_ready_url) {
		bool can_retry = m_cover_url != m_cover_failed_url ||
				now >= m_cover_retry_ms;
		if (can_retry) {
			if (str_starts_with(m_cover_url, "file://"))
				loadLocalCover(m_cover_url);
			else if (!m_image_request_active)
				startImageDownload(m_cover_url);
		}
	}
}

void SpotifyClient::handleApiResult(ApiRequestKind kind,
		const HTTPFetchResult &res)
{
	switch (kind) {
	case ApiRequestKind::TokenExchange:
		handleTokenExchange(res);
		break;
	case ApiRequestKind::TokenRefresh:
		handleTokenRefresh(res);
		break;
	case ApiRequestKind::GetPlayer:
		handlePlayer(res);
		break;
	case ApiRequestKind::ActionPlay:
	case ApiRequestKind::ActionPause:
	case ApiRequestKind::ActionNext:
	case ApiRequestKind::ActionPrev:
		handleAction(kind, res);
		break;
	default:
		break;
	}
}

void SpotifyClient::handleTokenExchange(const HTTPFetchResult &res)
{
	m_exchanging_code = false;
	if (!res.good()) {
		m_auth_status = "Login failed: " + extractSpotifyError(res);
		m_auth_changed = true;
		m_code_verifier.clear();
		m_oauth_state.clear();
		return;
	}
	Json::Value root;
	if (!parseJson(res.data, root) || !root.isObject() ||
			!root["access_token"].isString()) {
		m_auth_status = "Login failed: invalid response from Spotify.";
		m_auth_changed = true;
		return;
	}

	m_access_token = root["access_token"].asString();
	if (root["refresh_token"].isString() &&
			!root["refresh_token"].asString().empty())
		m_refresh_token = root["refresh_token"].asString();
	int expires_in = root["expires_in"].isInt()
			? root["expires_in"].asInt() : 3600;
	if (expires_in <= 0)
		expires_in = 3600;
	m_expires_at = (int64_t)std::time(nullptr) + expires_in;
	m_connected = true;
	m_code_verifier.clear();
	m_oauth_state.clear();
	m_retry_action = Action::None;
	m_retry_fetch = false;
	m_auth_status = "Connected.";
	m_auth_changed = true;
	if (!m_error.empty()) {
		m_error.clear();
		m_state_changed = true;
	}
	m_next_poll_ms = 0;
	m_next_refresh_ms = 0;
	saveAuth();

	if (m_menu_active && m_api_request == ApiRequestKind::None)
		startGetPlayer();
}

void SpotifyClient::handleTokenRefresh(const HTTPFetchResult &res)
{
	if (!res.good()) {
		std::string err = extractSpotifyError(res);
		bool invalid_grant = (res.response_code == 400 ||
				res.response_code == 401) &&
				err.find("invalid_grant") != std::string::npos;
		if (invalid_grant) {
			m_access_token.clear();
			m_refresh_token.clear();
			m_expires_at = 0;
			m_connected = false;
			m_auth_status = "Spotify session expired. Connect again.";
			saveAuth();
			clearPlayback();
			m_error.clear();
			m_auth_changed = true;
			m_state_changed = true;
			m_next_refresh_ms = 0;
		} else {
			setError("Could not refresh Spotify login: " + err);
			m_next_refresh_ms = porting::getTimeMs() + 10000;
		}
		m_retry_fetch = false;
		m_retry_action = Action::None;
		return;
	}

	Json::Value root;
	if (!parseJson(res.data, root) || !root.isObject() ||
			!root["access_token"].isString()) {
		setError("Could not refresh Spotify login: invalid response.");
		m_next_refresh_ms = porting::getTimeMs() + 10000;
		m_retry_fetch = false;
		m_retry_action = Action::None;
		return;
	}

	m_access_token = root["access_token"].asString();
	if (root["refresh_token"].isString() &&
			!root["refresh_token"].asString().empty())
		m_refresh_token = root["refresh_token"].asString();
	int expires_in = root["expires_in"].isInt()
			? root["expires_in"].asInt() : 3600;
	if (expires_in <= 0)
		expires_in = 3600;
	m_expires_at = (int64_t)std::time(nullptr) + expires_in;
	m_next_refresh_ms = 0;
	saveAuth();

	if (!m_error.empty()) {
		m_error.clear();
		m_state_changed = true;
	}

	Action retry_action = m_retry_action;
	bool retry_fetch = m_retry_fetch;
	m_retry_action = Action::None;
	m_retry_fetch = false;

	if (retry_fetch) {
		startGetPlayer();
	} else if (retry_action != Action::None) {
		startAction(retry_action);
	} else {
		m_next_poll_ms = porting::getTimeMs();
	}
}

void SpotifyClient::applyPlayback(bool has_playback, bool is_playing,
		const std::string &title, const std::string &artist,
		const std::string &album, const std::string &device,
		const std::string &image_url)
{
	bool changed = false;
	auto updateString = [&](std::string &dst, const std::string &src) {
		if (dst != src) {
			dst = src;
			changed = true;
		}
	};
	auto updateBool = [&](bool &dst, bool src) {
		if (dst != src) {
			dst = src;
			changed = true;
		}
	};

	updateBool(m_has_playback, has_playback);
	updateBool(m_is_playing, is_playing);
	updateString(m_title, title);
	updateString(m_artist, artist);
	updateString(m_album, album);
	updateString(m_device_name, device);
	updateString(m_cover_url, has_playback ? image_url : "");

	if (changed)
		m_state_changed = true;
}

void SpotifyClient::handlePlayer(const HTTPFetchResult &res)
{
	if (res.succeeded && res.response_code == 401) {
		m_retry_fetch = true;
		startTokenRefresh();
		return;
	}

	const u64 now = porting::getTimeMs();

	if (!res.good()) {
		if (!res.succeeded)
			setError("Spotify: " + extractSpotifyError(res));
		else if (res.response_code == 403)
			setError("Spotify refused playback state. Check Premium and permissions.");
		else if (res.response_code == 429)
			setError("Spotify rate limit. Try again later.");
		else
			setError("Spotify: " + extractSpotifyError(res));
		m_next_poll_ms = now + (res.response_code == 429 ? 10000 : 5000);
		return;
	}

	if (res.response_code == 204 || res.data.empty()) {
		clearPlayback();
		if (!m_error.empty() && now >= m_error_until_ms) {
			m_error.clear();
			m_state_changed = true;
		}
		m_next_poll_ms = now + 2500;
		return;
	}

	Json::Value root;
	if (!parseJson(res.data, root) || !root.isObject()) {
		setError("Spotify: invalid playback response.");
		m_next_poll_ms = now + 5000;
		return;
	}

	bool has_playback = false;
	bool is_playing = false;
	std::string title;
	std::string artist;
	std::string album;
	std::string device;
	std::string image_url;

	if (root["is_playing"].isBool())
		is_playing = root["is_playing"].asBool();
	if (root["device"].isObject() && root["device"]["name"].isString())
		device = root["device"]["name"].asString();

	const Json::Value &item = root["item"];
	if (item.isObject()) {
		has_playback = true;
		if (item["name"].isString())
			title = item["name"].asString();

		const bool is_episode = item["type"].isString() &&
				item["type"].asString() == "episode";
		if (is_episode) {
			const Json::Value &show = item["show"];
			if (show.isObject()) {
				if (show["name"].isString())
					album = show["name"].asString();
				if (show["publisher"].isString())
					artist = show["publisher"].asString();
				if (artist.empty())
					artist = album;
			}
			image_url = pickImageUrl(item["images"]);
			if (image_url.empty())
				image_url = pickImageUrl(show["images"]);
		} else {
			const Json::Value &artists = item["artists"];
			if (artists.isArray()) {
				for (Json::ArrayIndex i = 0; i < artists.size(); ++i) {
					const Json::Value &a = artists[i];
					if (!a.isObject() || !a["name"].isString())
						continue;
					if (!artist.empty())
						artist += ", ";
					artist += a["name"].asString();
				}
			}
			const Json::Value &album_obj = item["album"];
			if (album_obj.isObject()) {
				if (album_obj["name"].isString())
					album = album_obj["name"].asString();
				image_url = pickImageUrl(album_obj["images"]);
			}
		}
	}

	applyPlayback(has_playback, is_playing, title, artist, album, device,
			image_url);
	if (!m_error.empty() && now >= m_error_until_ms) {
		m_error.clear();
		m_state_changed = true;
	}
	m_next_poll_ms = now + 2500;
}

void SpotifyClient::handleAction(ApiRequestKind kind,
		const HTTPFetchResult &res)
{
	Action action = Action::None;
	switch (kind) {
	case ApiRequestKind::ActionPlay: action = Action::Play; break;
	case ApiRequestKind::ActionPause: action = Action::Pause; break;
	case ApiRequestKind::ActionNext: action = Action::Next; break;
	case ApiRequestKind::ActionPrev: action = Action::Previous; break;
	default: break;
	}

	if (res.succeeded && res.response_code == 401) {
		m_retry_action = action;
		startTokenRefresh();
		return;
	}

	const u64 now = porting::getTimeMs();
	if (res.good()) {
		if (!m_error.empty()) {
			m_error.clear();
			m_state_changed = true;
		}
		// Give Spotify a moment to update, then poll the new state.
		m_next_poll_ms = now + 300;
		return;
	}

	std::string err = extractSpotifyError(res);
	if (res.response_code == 403)
		setError("Spotify refused playback control (Premium needed): " + err);
	else if (res.response_code == 404)
		setError("No active Spotify device. Open Spotify on a device.");
	else if (res.response_code == 429)
		setError("Spotify rate limit. Try again later.");
	else
		setError("Spotify: " + err);
	m_next_poll_ms = now + 300;
}

void SpotifyClient::handleImageResult(const HTTPFetchResult &res)
{
	std::string url = m_image_request_url;
	m_image_request_active = false;
	m_image_request_url.clear();

	if (url.empty() || url != m_cover_url)
		return;

	if (!res.good() || res.data.empty() ||
			!applyCoverImageData(url, res.data)) {
		m_cover_failed_url = url;
		m_cover_retry_ms = porting::getTimeMs() + 15000;
	}
}

void SpotifyClient::loadLocalCover(const std::string &url)
{
	std::string data;
	const std::string path = decodeFileUrlPath(url);
	if (!fs::ReadFile(path, data, false) || data.empty() ||
			!applyCoverImageData(url, data)) {
		m_cover_failed_url = url;
		m_cover_retry_ms = porting::getTimeMs() + 15000;
	}
}

bool SpotifyClient::applyCoverImageData(const std::string &url,
		const std::string &data)
{
	auto *device = RenderingEngine::get_raw_device();
	auto *driver = RenderingEngine::get_video_driver();
	if (!device || !driver || !m_tsrc)
		return false;

	auto *ifs = device->getFileSystem();
	if (!ifs)
		return false;

	io::IReadFile *mem = ifs->createMemoryReadFile(data.data(),
			(s32)data.size(), "spotify_cover");
	if (!mem)
		return false;
	video::IImage *img = driver->createImageFromFile(mem);
	mem->drop();
	if (!img)
		return false;

	m_tsrc->insertSourceImage(SPOTIFY_COVER_TEXTURE, img);
	img->drop();

	m_cover_ready_url = url;
	m_cover_failed_url.clear();
	m_state_changed = true;
	return true;
}

void SpotifyClient::pollMpris()
{
#if defined(__linux__)
	const u64 now = porting::getTimeMs();
	std::string chosen_bus;
	bool has_playback = false;
	bool is_playing = false;
	std::string title, artist, album, cover, media_url, status_text;

	for (const std::string &bus : listMprisPlayers()) {
		std::string out;
		if (!runMprisCommand("call --session --dest " + bus +
				" --object-path " + MPRIS_OBJECT_PATH +
				" --method org.freedesktop.DBus.Properties.GetAll "
				"org.mpris.MediaPlayer2.Player", out))
			continue;

		std::string url;
		extractGvariantString(out, "xesam:url", url);
		const bool spotify_bus = lowercase(bus).find("spotify") != std::string::npos;
		const bool spotify_url = lowercase(url).find("spotify.com") != std::string::npos;
		if (!spotify_bus && !spotify_url)
			continue;

		chosen_bus = bus;
		extractGvariantString(out, "PlaybackStatus", status_text);
		is_playing = status_text == "Playing";
		extractGvariantString(out, "xesam:title", title);
		extractGvariantStringArray(out, "xesam:artist", artist);
		extractGvariantString(out, "xesam:album", album);
		extractGvariantString(out, "mpris:artUrl", cover);
		media_url = url;
		has_playback = !title.empty() || !artist.empty() || !media_url.empty();
		break;
	}

	auto setStatus = [&](const std::string &status) {
		if (m_auth_status != status) {
			m_auth_status = status;
			m_auth_changed = true;
		}
	};

	if (chosen_bus.empty()) {
		if (m_mpris_available) {
			m_mpris_available = false;
			m_mpris_bus.clear();
			clearPlayback();
			m_state_changed = true;
		}
		setStatus("No local Spotify player found. Open Spotify desktop or open.spotify.com in a browser on this PC.");
		m_next_mpris_poll_ms = now + 2500;
		return;
	}

	if (!m_mpris_available || m_mpris_bus != chosen_bus) {
		m_mpris_available = true;
		m_mpris_bus = chosen_bus;
		m_state_changed = true;
	}
	setStatus("Connected to local Spotify (no login needed).");

	if (str_starts_with(cover, "spotify:image:"))
		cover = "https://i.scdn.co/image/" + cover.substr(14);

	applyPlayback(has_playback, is_playing, title, artist, album,
			"Local Spotify", has_playback ? cover : "");
	if (!m_error.empty() && now >= m_error_until_ms) {
		m_error.clear();
		m_state_changed = true;
	}
	m_next_mpris_poll_ms = now + 2500;
#else
	m_next_mpris_poll_ms = porting::getTimeMs() + 2500;
#endif
}

void SpotifyClient::runMprisAction(Action action)
{
#if defined(__linux__)
	if (m_mpris_bus.empty()) {
		pollMpris();
		if (m_mpris_bus.empty())
			return;
	}
	const char *method = nullptr;
	switch (action) {
	case Action::Play:
	case Action::Pause:
		method = "PlayPause";
		break;
	case Action::Next:
		method = "Next";
		break;
	case Action::Previous:
		method = "Previous";
		break;
	default:
		return;
	}
	std::string out;
	if (!runMprisCommand("call --session --dest " + m_mpris_bus +
			" --object-path " + MPRIS_OBJECT_PATH +
			" --method org.mpris.MediaPlayer2.Player." + method, out)) {
		setError("Could not control the local Spotify player.");
		m_next_mpris_poll_ms = porting::getTimeMs() + 2500;
		return;
	}

	// Quick visual feedback; the next poll corrects it if the request failed.
	if (action == Action::Play && m_has_playback && !m_is_playing) {
		m_is_playing = true;
		m_state_changed = true;
	} else if (action == Action::Pause && m_is_playing) {
		m_is_playing = false;
		m_state_changed = true;
	}
	if (!m_error.empty()) {
		m_error.clear();
		m_state_changed = true;
	}
	m_next_mpris_poll_ms = porting::getTimeMs() + 300;
#else
	(void)action;
#endif
}
