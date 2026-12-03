# Broadcast Cut

Broadcast Cut gives you 0.5 to 10 seconds to keep an unexpected moment out of your stream, recording, or virtual camera. You see the live program in OBS.

## Install

Close OBS and install the package for your platform.

- **Windows (OBS 33+)** — Run the x64 installer. For portable OBS, extract the ZIP into the installation’s `plugins` folder.
- **macOS** — Run the universal PKG.
- **Ubuntu 24.04 (x86-64)** — Open the DEB with your package installer.

## Use it

1. Open **Docks → Broadcast Cut**. Choose your outputs and safety delay. **Send audio to OBS monitoring device** works on its own or with any other output. The device name appears below the checkbox. For recordings, you can change the prefix or leave it blank for just the timestamp. For example, `Match` produces `Match 2026-11-30 18-45-00.mp4`.
2. Choose a **Cover scene**, or leave **Black and silence** selected. Build the scene in OBS with the camera, filters, and sounds you want viewers to see and hear during a cut. Set music to loop in its Media Source properties.
3. Start from the dock. The selected outputs start once the safety buffer fills. You can press **Cut broadcast** even while it fills. A cut discards the buffered footage and shows the cover scene live. Each audio track plays the sources assigned to it in that scene. The regular OBS start buttons bypass the delay.
4. Press **Resume broadcast** when it’s safe. The cover stays up for one full delay while fresh footage fills the buffer.

To reuse a cover from 0.2.0, add its image or audio file to an OBS scene and select that scene in the dock.

You can bind **Broadcast Cut: cut / resume protected feed** under **Settings → Hotkeys**. For YouTube, select **YouTube – RTMPS** in OBS. With Twitch Enhanced Broadcasting enabled, one cut covers every quality of the main SDR canvas, the optional VOD audio track, and the dock’s recording.

## TikTok Studio and virtual cables

In TikTok Studio, select **OBS Virtual Camera** for video and your virtual cable’s recording end for the microphone. If you already use that cable, keep it selected.

In OBS, choose the cable’s playback end under **Settings → Audio → Monitoring Device**. In the dock, check **Virtual camera** and **Send audio to OBS monitoring device**. In **Advanced Audio Properties**, turn off direct monitoring for individual sources and include the sources TikTok should hear on your stream audio track.

Start from the dock. TikTok now receives delayed video and the protected stream audio mix, including the cover scene’s audio. Keep separate microphones, desktop captures, and other direct inputs disabled in TikTok if they should follow the cut.
