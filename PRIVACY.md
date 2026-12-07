# SmartTubePS4 Privacy Policy

**Effective date: December 7, 2026**

## 1. About SmartTubePS4

SmartTubePS4 is a community-developed homebrew application for PlayStation 4 that provides a television-style interface for discovering and watching YouTube content.

This policy explains what information the application may access, how it is used, and where it is stored.

## 2. Google and YouTube account access

If you choose **YouTube Account** sign-in, SmartTubePS4 uses Google's OAuth device authorization flow. You complete authorization on Google's website; SmartTubePS4 does not ask you to enter your Google password into the application.

With your permission, the application requests the YouTube read-only scope:

`https://www.googleapis.com/auth/youtube.readonly`

This permission may be used to retrieve YouTube account data and content that the app's implemented features support, such as subscription-related information. The app does not use this scope to upload videos, change subscriptions, or modify your Google Account.

Google processes authentication and YouTube API requests under Google's own privacy policy:
https://policies.google.com/privacy

## 3. Information stored on your console

To keep you signed in, SmartTubePS4 stores OAuth configuration and authentication tokens in the application's local data directory on your PlayStation 4. The expected files are:

- `/data/SmartTubePS4/oauth.json` — OAuth client configuration.
- `/data/SmartTubePS4/token.json` — authentication tokens returned by Google.

The application does not need your Google password. Treat your console and its application data as private: someone who obtains a valid token may be able to access information allowed by that token.

You can remove the locally stored token to sign out and can revoke the application's access from your Google Account security settings.

## 4. Network requests and third-party services

When you use account features, SmartTubePS4 communicates with Google authentication services and YouTube APIs. When you check for app updates, it communicates with GitHub to retrieve release information and update packages.

Those services receive the technical information necessary to handle the requests, such as network connection information and request data. Their handling of that information is governed by their own policies:

- Google: https://policies.google.com/privacy
- YouTube Terms: https://www.youtube.com/t/terms
- GitHub Privacy Statement: https://docs.github.com/en/site-policy/privacy-policies/github-privacy-statement

## 5. Collection, sale, and advertising

The SmartTubePS4 project does not operate its own user-account database or advertising service. The project does not sell users' personal information.

Information is sent to Google or GitHub when needed for the features described in this policy. SmartTubePS4 does not control the privacy practices of those third-party services.

## 6. Data retention and deletion

OAuth tokens remain in the application's local data storage until they are deleted, the app's data is cleared, or the application is uninstalled. You can also revoke SmartTubePS4's authorization through your Google Account.

Requests made directly to Google, YouTube, or GitHub may be subject to those services' own retention practices.

## 7. Children's privacy

SmartTubePS4 is not intended to knowingly collect personal information directly from children. Parents and guardians should supervise children's use of PlayStation, Google accounts, and YouTube.

## 8. Security

SmartTubePS4 uses local storage for its OAuth configuration and tokens. No software or storage method can be guaranteed completely secure. Keep your console, account, and application data protected, and revoke access if you believe your token has been exposed.

## 9. Changes to this policy

This policy may be updated when SmartTubePS4's features or data practices change. The latest version will be published at this URL.

## 10. Contact

For privacy questions or concerns, contact the project through the SmartTubePS4 GitHub repository:

https://github.com/Maker-boop/SmartTubePS4/issues
