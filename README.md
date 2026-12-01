# Broadcast Cut

Broadcast Cut gives you a short delay to keep an unexpected moment out of your stream or recording. You see the live program in OBS. Your viewers see it 0.5 to 10 seconds later.

## Install

Close OBS and install the package for your platform.

- **Windows (OBS 33+)** — Run the x64 installer. For portable OBS, extract the ZIP into the installation’s `plugins` folder.
- **macOS** — Run the universal PKG.
- **Ubuntu 24.04 (x86-64)** — Open the DEB with your package installer.

## Use it

1. Open **Docks → Broadcast Cut**. Choose a delay and an optional cover image. An empty image gives you a black screen. For recordings, you can change the prefix or leave it blank for just the timestamp. For example, `Match` produces `Match 2026-11-30 18-45-00.mp4`.
2. Choose **Stream only**, **Record only**, or **Stream and record**. Start from the dock. The regular OBS buttons bypass the delay.
3. When something happens, press **Cut broadcast** before the delay runs out. The buffered footage is discarded, the cover goes up, and the audio goes silent.
4. Press **Resume broadcast** when it’s safe. The cover stays up for one full delay while fresh footage fills the buffer.

You can bind **Broadcast Cut: cut / resume protected feed** under **Settings → Hotkeys**. For YouTube, select **YouTube – RTMPS** in OBS. With Twitch Enhanced Broadcasting enabled, one cut covers every quality of the main SDR canvas, the optional VOD audio track, and the dock’s recording.
