# YouTube account and in-app update feature plan

This work is developed on `feature/youtube-account-and-app-updater`, based on the premium UI currently on `main`. It must not change `native/src/player_view.c`, AvPlayer ABI declarations, video output, audio output, or the playback state machine.

## YouTube account

- Use Google's TV / limited-input device authorization flow. The PS4 displays a short code and verification URL; the user completes Google sign-in on a phone, tablet, or computer.
- Never request or store a Google password in SmartTubePS4.
- Use the YouTube Data API with the read-only scope `https://www.googleapis.com/auth/youtube.readonly`.
- Load the authenticated user's subscriptions with `subscriptions.list?part=snippet,contentDetails&mine=true`, including pagination.
- Keep OAuth client configuration external to source control. The build must not contain a client secret. The user will need a Google OAuth client ID configured for a TV / limited-input device.
- Provide visible signed-out, waiting-for-approval, connected, expired-token, and error states, plus a disconnect action.
- Store tokens only in the app's user-data area with restrictive file permissions; do not print tokens in logs or diagnostics.
- The History page must show locally recorded SmartTubePS4 watches. The official YouTube Data API does not expose a user's server-side watch-history playlist. A future import action may accept a Google Takeout export; it must be described as an import, not live synchronization.

## App updates

- Add Settings actions to check for a newer GitHub release and download the matching PS4 `.pkg` to app user storage.
- Validate the release version and asset name before downloading; reject unexpected URLs, redirects, content types, oversized files, and incomplete downloads.
- Verify a published SHA-256 digest before reporting the download as ready.
- Do not attempt to overwrite the running EBOOT or silently install a package. Show the saved path and tell the user to install the downloaded package using their PS4 homebrew package installer.
- Show checking, update available, downloading, verified, up-to-date, and error states. Never claim an update is ready before download and digest verification finish.

## Implementation order

1. Add isolated portable parsing and validation tests for release metadata and OAuth device-flow responses.
2. Add bounded HTTPS helpers to the existing SceHttp transport without changing the AvPlayer request path.
3. Implement update check/download and expose it through Settings.
4. Implement device authorization, token refresh/disconnect, and subscription retrieval.
5. Wire the History page to a local watch-history store; add Takeout import only after its input format is validated.
6. Run host tests and the OpenOrbis CI package build. Keep the PR draft/unmerged until the user can test the resulting PKG on PS4 firmware 14.02.

## Acceptance and safety checks

- No secrets, refresh tokens, or authorization codes appear in logs, test fixtures, or committed files.
- All HTTP response sizes and URLs are bounded and validated.
- OAuth polling respects Google's interval and expiry values, including `slow_down`.
- Pagination stops safely on missing or repeated page tokens.
- Update downloads are written to a temporary file and renamed only after complete SHA-256 verification.
- A failed check/download leaves the currently installed app and existing user history untouched.
- The AvPlayer source and ABI files remain unchanged in this feature branch.
