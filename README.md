# Broadcast Cut

Broadcast Cut delays your stream, recording, or virtual camera by 0.5 to 10 seconds. Your OBS preview stays live, giving you time to cut an unexpected moment before it reaches viewers.

<img width="369" height="377" alt="image" src="https://github.com/user-attachments/assets/4cad3b07-778b-4322-8a91-b466540390ce" />

## Install

Close OBS and download the package for your platform from [Releases](https://github.com/prgmitchell/broadcast-cut/releases/latest).

- **Windows (OBS 33+)** — Run the x64 installer. For portable OBS, extract the ZIP into the installation’s `plugins` folder.
- **macOS** — Run the universal PKG.
- **Ubuntu 24.04 (x86-64)** — Install the DEB.

## Use Broadcast Cut

1. Open **Docks → Broadcast Cut**. Choose your outputs, safety delay, and **Cover scene**. The default cover is **Black and silence**.
2. Start from the dock. Your outputs begin once the buffer fills. The regular OBS start buttons bypass the delay.
3. Press **Cut broadcast** to discard buffered video and audio and show your cover scene live. You can cut during startup, too.
4. Press **Resume broadcast** when it’s safe. The cover stays up for one full delay while the buffer refills.

To cut and resume with one key, bind **Broadcast Cut: cut / resume protected feed** under **Settings → Hotkeys**. With Twitch Enhanced Broadcasting, a cut covers every quality of the main SDR canvas and the optional VOD audio track.

## TikTok Studio with a virtual cable

1. In OBS, select the cable’s playback device under **Settings → Audio → Monitoring Device**. In **Advanced Audio Properties**, turn off monitoring for individual sources and assign them to your stream audio track.
2. In the dock, enable **Virtual camera** and **Send audio to OBS monitoring device**.
3. In TikTok Studio, select **OBS Virtual Camera** for video and the cable’s recording device for audio. Disable any direct microphone or desktop audio inputs that would bypass the cut.
