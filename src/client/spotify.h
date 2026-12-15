// Luanti
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include <cstdint>
#include <string>

#include "httpfetch.h"

class Client;
class IWritableTextureSource;

/*
 * Client-side Spotify controller.
 *
 * On Linux it controls a local Spotify player (desktop app or a browser tab
 * with open.spotify.com) through MPRIS over D-Bus. This needs no login and no
 * Spotify Developer app. If no local player is available, it can fall back to
 * the Spotify Web API with the Authorization Code + PKCE flow. The Web API
 * needs a Spotify Developer app (client ID) and a registered redirect URI.
 * Access and refresh tokens are stored in <user>/client/spotify.json.
 */
class SpotifyClient
{
public:
	explicit SpotifyClient(Client *client);
	~SpotifyClient();

	// Called every frame from the main thread.
	void update();
	// Whether a Spotify UI (pause menu / login form) is currently visible.
	void setMenuActive(bool active);
	// Triggers an immediate state refresh when the pause menu is opened.
	void onMenuOpened();

	bool isConnected() const { return m_connected || m_mpris_available; }
	bool hasWebConnection() const { return m_connected; }
	bool usingMpris() const { return !m_connected && m_mpris_available; }

	// Account / OAuth
	std::string getClientId() const { return m_client_id; }
	void setClientId(const std::string &client_id);
	std::string getRedirectUri() const;
	std::string getStatusText() const;
	bool beginAuth();
	bool completeAuth(const std::string &pasted);
	void disconnect();

	// Playback control
	void requestPlayPause();
	void requestNext();
	void requestPrevious();
	void requestRefresh();

	bool hasPlayback() const { return m_has_playback; }
	bool isPlaying() const { return m_is_playing; }
	std::string getTrackTitle() const { return m_title; }
	std::string getArtistText() const { return m_artist; }
	std::string getAlbumText() const { return m_album; }
	std::string getPlaybackStatus() const;
	std::string getCoverTexture() const { return "spotify_cover"; }
	bool isCoverReady() const;

	// Redraw notifications consumed by GameFormSpec.
	bool consumeStateChanged();
	bool consumeAuthChanged();

private:
	enum class ApiRequestKind {
		None,
		TokenExchange,
		TokenRefresh,
		GetPlayer,
		ActionPlay,
		ActionPause,
		ActionNext,
		ActionPrev,
	};

	enum class Action {
		None,
		Play,
		Pause,
		Next,
		Previous,
	};

	void loadAuth();
	void saveAuth() const;
	std::string getAuthPath() const;

	void startApiRequest(ApiRequestKind kind, const HTTPFetchRequest &req);
	HTTPFetchRequest makeApiRequest(HttpMethod method, const std::string &path) const;
	void startGetPlayer();
	void startAction(Action action);
	void startTokenRefresh();
	void startImageDownload(const std::string &url);
	void loadLocalCover(const std::string &url);
	bool applyCoverImageData(const std::string &url, const std::string &data);
	void pollMpris();
	void runMprisAction(Action action);
	void applyPlayback(bool has_playback, bool is_playing,
			const std::string &title, const std::string &artist,
			const std::string &album, const std::string &device,
			const std::string &image_url);
	void pollApi();
	void pollImage();
	void handleApiResult(ApiRequestKind kind, const HTTPFetchResult &res);
	void handleTokenExchange(const HTTPFetchResult &res);
	void handleTokenRefresh(const HTTPFetchResult &res);
	void handlePlayer(const HTTPFetchResult &res);
	void handleAction(ApiRequestKind kind, const HTTPFetchResult &res);
	void handleImageResult(const HTTPFetchResult &res);
	void clearPlayback();
	void setError(const std::string &error);
	bool needRefresh() const;

	Client *m_client = nullptr;
	IWritableTextureSource *m_tsrc = nullptr;

	u64 m_api_caller = 0;
	u64 m_image_caller = 0;

	// Account / OAuth state
	std::string m_client_id;
	std::string m_access_token;
	std::string m_refresh_token;
	int64_t m_expires_at = 0;
	bool m_connected = false;
	bool m_mpris_available = false;
	std::string m_mpris_bus;
	u64 m_next_mpris_poll_ms = 0;
	std::string m_auth_status = "Not connected.";
	std::string m_auth_error;
	bool m_exchanging_code = false;
	std::string m_code_verifier;
	std::string m_oauth_state;
	std::string m_auth_url;

	// API state
	ApiRequestKind m_api_request = ApiRequestKind::None;
	Action m_pending_action = Action::None;
	Action m_retry_action = Action::None;
	bool m_retry_fetch = false;
	u64 m_next_poll_ms = 0;
	u64 m_next_refresh_ms = 0;
	bool m_menu_active = false;

	// Image download state
	bool m_image_request_active = false;
	std::string m_image_request_url;
	std::string m_cover_url;
	std::string m_cover_ready_url;
	std::string m_cover_failed_url;
	u64 m_cover_retry_ms = 0;

	// Playback state
	bool m_has_playback = false;
	bool m_is_playing = false;
	std::string m_title;
	std::string m_artist;
	std::string m_album;
	std::string m_device_name;
	std::string m_error;
	u64 m_error_until_ms = 0;

	// UI redraw flags
	bool m_state_changed = false;
	bool m_auth_changed = false;
};
