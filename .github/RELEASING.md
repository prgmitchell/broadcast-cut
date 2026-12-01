# Building and releasing

`buildspec.json` defines the plugin identity, version and pinned OBS build dependencies. The Windows and macOS CMake presets fetch their SDKs. Linux uses the OBS packages from the OBS Project Ubuntu PPA. The commands and runner versions used for all three platforms are in [the build workflow](workflows/build.yml).

A manual run on `main` builds installable packages without creating a release. Pushing a version tag matching the buildspec (for example `v0.1.0`) creates a draft after the signed Windows installer and ZIP, universal macOS PKG and ZIP, and Linux x86-64 DEB and archive are available. The draft includes SHA-256 checksums for all six files. Pull requests build without signing credentials.

## Windows signing

Use the same Azure Artifact Signing application and certificate profile as the other plugins. On GitHub, create the `windows-release` environment. Restrict deployment to `main` and release tags. Set these environment **variables** from the existing signing configuration:

- `AZURE_CLIENT_ID`, `AZURE_TENANT_ID`, `AZURE_SUBSCRIPTION_ID`
- `AZURE_ARTIFACT_SIGNING_ENDPOINT`, `AZURE_ARTIFACT_SIGNING_ACCOUNT`, `AZURE_ARTIFACT_SIGNING_PROFILE`

Add a federated credential for **this repository and environment** to the existing Microsoft Entra application. Use issuer `https://token.actions.githubusercontent.com`, audience `api://AzureADTokenExchange`, and the exact subject for this repository’s `windows-release` environment. For new repositories using immutable subjects, the format is `repo:OWNER@OWNER_ID/REPO@REPO_ID:environment:windows-release`. GitHub assigns the repository ID when the repository is created. [GitHub OIDC subject reference](https://docs.github.com/en/actions/reference/security/oidc#immutable-subject-claims)

The signing job verifies the publisher and timestamp on each DLL, installer and embedded uninstaller before uploading. For local unsigned packaging, install Inno Setup 6, stage a Windows build, and run `.github/scripts/Package-Windows.ps1 -SourceDirectory <stage>/broadcast-cut`.

## Apple signing

The default macOS build includes an ad-hoc signed universal plugin. To distribute with Developer ID, set `MACOS_SIGNING_APPLICATION_IDENTITY`, `MACOS_SIGNING_INSTALLER_IDENTITY`, `MACOS_SIGNING_CERT` (base64 PKCS12 containing both identities), and `MACOS_SIGNING_CERT_PASSWORD` as GitHub secrets. Provide `MACOS_NOTARIZATION_USERNAME` and `MACOS_NOTARIZATION_PASSWORD` to notarize and staple the installer. Azure signing applies to Windows.

## Compatibility

Broadcast Cut uses public libobs and frontend APIs for program capture, output control, the stream key and hotkeys. Twitch's Go Live negotiation lives in `src/enhanced-broadcast.cpp`. The protocol sends the service key and machine capabilities to Twitch. The plugin keeps session keys in memory. OBS profile setting names used by the dock and negotiation code, and the Go Live schema, are the compatibility points to review when upgrading. The wire models and capability collectors in `src/golive/` were adapted from [OBS Studio 33.0.3](https://github.com/obsproject/obs-studio/tree/33.0.3/frontend/utility).

For a release rehearsal, send synthetic video and audio to a local RTMP receiver. Debug builds also accept a loopback Go Live endpoint via `--config-url` for use with a synthetic stream key. Decode each quality and audio track and the MP4 across a cut and resume. Stop once while connecting and once while streaming. The dock should return to idle in both cases and the receiver should disconnect.
