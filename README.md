# Broadcast Cut

Broadcast Cut gives you 0.5 to 10 seconds to keep an unexpected moment out of your stream, recording, or virtual camera. You see the live program in OBS.

## Install

Close OBS and install the package for your platform.

- **Windows (OBS 33+)** — Run the x64 installer. For portable OBS, extract the ZIP into the installation’s `plugins` folder.
- **macOS** — Run the universal PKG.
- **Ubuntu 24.04 (x86-64)** — Open the DEB with your package installer.

## Use it

1. Open **Docks → Broadcast Cut**. Choose your outputs and safety delay. For recordings, you can change the prefix or leave it blank for just the timestamp. For example, `Match` produces `Match 2026-11-30 18-45-00.mp4`.
2. Choose an optional cover image and audio file. The default cover is black and silent. Enable **Loop cover audio** to repeat the clip, or let it play once and fall silent.
3. Start from the dock. Press **Cut broadcast** before the delay runs out to discard the buffered footage, show the cover, and start the clip from the beginning. The regular OBS start buttons bypass the delay.
4. Press **Resume broadcast** when it’s safe. The cover stays up for one full delay while fresh footage fills the buffer.

You can bind **Broadcast Cut: cut / resume protected feed** under **Settings → Hotkeys**. For YouTube, select **YouTube – RTMPS** in OBS. With Twitch Enhanced Broadcasting enabled, one cut covers every quality of the main SDR canvas, the optional VOD audio track, and the dock’s recording.
