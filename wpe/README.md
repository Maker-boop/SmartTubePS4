# SmartTube WPE overlay

This overlay modifies the pinned OrbisWeb checkout at build time. It does not
replace OrbisWeb's WebKit/WPE process manager or start the PS4 system browser.

## What it does now

- Registers `smarttube://` as an internal WebKit URI scheme.
- Serves `wpe/ui/index.html` from the packaged app.
- Opens `smarttube://home` as the app's home page (session restoration is disabled for the SmartTube shell).
- The search form navigates inside the same WebKit view to YouTube's official
  search page. Playback remains on YouTube's official website/player, including
  its normal controls and advertising.

## Apply

From the repository root after a recursive submodule checkout:

```sh
git submodule update --init --recursive
python3 tools/apply_wpe_overlay.py
```

The script is idempotent and fails closed if its upstream source anchors have
changed. It only writes inside `vendor/orbisweb`.

## Not implemented yet

The current page is the first in-app shell, not the complete SmartTube feed.
The portable InnerTube request builder/parser is connected to a same-origin WPE URI endpoint. The WPE UI process uses libsoup's asynchronous HTTPS API and returns parsed video IDs/titles as JSON; it does not call the native SceHttp transport.
Favorites, queue, search-result cards, player state, and remote input mapping
still need implementation and console validation.

Do not distribute this overlay as a working WPE PKG until all four OrbisWeb
processes and assets have been built and the resulting package has been tested
on the target PS4.
