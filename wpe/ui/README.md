# SmartTubePS4 browser UI

This is a static HTML/JavaScript front end intended to be opened in the upstream OrbisWeb browser. It does not compile or modify OrbisWeb, WebKit, C++, or the upstream PS4 PKG.

## Deployment

The workflow `.github/workflows/wpe-ps4-build.yml` validates the page on a standard `ubuntu-latest` runner and publishes `wpe/ui/` to GitHub Pages. In repository settings, set **Pages → Build and deployment → Source** to **GitHub Actions** if Pages has not been enabled before.

After a successful deployment, open the published Pages URL in OrbisWeb and set it as the browser's home/start page using OrbisWeb's own settings. The upstream OrbisWeb PKG remains unchanged; this is a hosted web app, not a replacement branded PS4 PKG.

## YouTube API key

Search and public popular feeds use the official YouTube Data API v3 directly from JavaScript. No `/api/search` server, compiled `feed_bridge`, or native process is required.

1. Create a Google Cloud project and enable **YouTube Data API v3**.
2. Create an API key.
3. Restrict the key to the YouTube Data API v3 and the deployed Pages HTTP referrer (for the default project URL, `https://maker-boop.github.io/SmartTubePS4/*`).
4. Open SmartTube in OrbisWeb, choose **API Key**, enter the key in the on-page field, and select **Save key**. It is stored in that browser profile's local storage and is not committed to this repository.

The key is visible to the browser running the page. Referrer/API restrictions are important; do not use an unrestricted key. Google may enforce quota limits, and search requests consume more quota than the public popular-video feed.

The **Creators** section performs a public video search. A personal subscriptions feed is not included: that requires a separate Google OAuth sign-in flow and user authorization.

## Playback and controller

Video playback uses YouTube's official IFrame Player API and embedded `/embed/VIDEO_ID` player. YouTube controls, availability restrictions, and ads remain in effect.

DualShock 4 support uses the browser Gamepad API:
- D-pad: move focus through navigation and video cards
- Cross: activate the focused item; toggle playback while a video is playing
- Circle: close the details/player view
- L1/R1 or D-pad left/right in the player: seek 10 seconds

The browser must grant/dispatch Gamepad API access. Actual controller behavior still needs confirmation on the target PS4/OrbisWeb version.
