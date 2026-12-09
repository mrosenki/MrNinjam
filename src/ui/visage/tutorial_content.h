#pragma once

#include <array>
#include <span>
#include <string_view>

namespace mrninjam::ui::mixer::tutorial {

enum class Target {
  None, Connect, Browser, Beat, Vote, Chat, Masters, SendSettings, Receive, Record, RawExport, Io
};

enum class ChapterId { GettingStarted, Inputs, Monitors, Connection, Chat, Remote, Record, Workspace, Count };

struct Step {
  std::string_view title;
  std::string_view body;
  Target target = Target::None;
  std::string_view link;
  ChapterId related = ChapterId::Count;
  std::size_t related_step = 0;
};

struct Chapter {
  std::string_view title;
  std::span<const Step> steps;
};

inline constexpr Step kGettingStarted[] = {
    {"Use this guide", "Open Topics at the top right to browse chapters or search their contents. Each panel's ? opens its chapter. Green links reveal controls. Purple links take you to another tutorial step. Use the Back arrow to resume where you left off."},
    {"Keep the guide beside your controls", "Use the left or right pin button to keep Tutorials visible while the rack scrolls. Drag the grip to adjust its width. Click the active pin again to return Tutorials to the rack."},
    {"Set up your first session", "MrNinjam connects your DAW to a NINJAM room. You play along with audio from the previous interval. Start by routing an input, set up monitoring, then join a room.", Target::None, {}, ChapterId::Inputs},
};
inline constexpr Step kInputs[] = {
    {"Choose DAW inputs and outputs", "Use DAW I/O in the header to choose how many channels MrNinjam exposes. Route your instrument or microphone to a plugin input in the DAW.", Target::Io, "Show DAW I/O"},
    {"Add and route a send", "In the Local Sends panel, choose Add Send. Open the settings overlays with the gear button. Check DAW Input and Mon Out, and enter a track name if useful.", Target::SendSettings, "Show Send Settings"},
    {"Set the outgoing level", "Raise the orange SEND fader while playing and check the meter. ON includes the channel in your send. MONITOR and MON PAN set what you hear locally.", Target::None, {}, ChapterId::Monitors},
};
inline constexpr Step kMonitors[] = {
    {"Balance the room and your instrument", "In the Monitor Masters panel, adjust Local Monitor and Remote Return independently. These controls change your listening mix.", Target::Masters, "Show Monitor Masters"},
    {"Set the click level and output", "Turn the metronome on in the header. Use the Metronome strip for click level, pan and DAW Out."},
    {"Audition another signal path", "Use AUD on a local or remote channel to listen to its send or record path. Use MON to return to the monitor path.", Target::None, {}, ChapterId::Connection},
};
inline constexpr Step kConnection[] = {
    {"Find a room", "Open Browse Servers in the Connect Session panel. Filter public rooms by name or choose a recent server. Selecting a room fills in the server host.", Target::Browser, "Show Server Browser"},
    {"Connect to the session", "Confirm the host and username. Enter a password if the server requires one. Click Connect and accept the server licence if prompted.", Target::Connect, "Show Connect Session"},
    {"Check the connection", "The header shows the current connection status. The Connect Session panel also provides server licence information and diagnostic logs. Once you are in the room, you can send a chat message.", Target::None, {}, ChapterId::Chat, 2},
};
inline constexpr Step kChat[] = {
    {"Follow the interval", "Turn on B in the Chat / Vote panel. The ring shows your current beat. BPM is the tempo, and BPI is the number of beats in each interval.", Target::Beat, "Show the Beat Guide"},
    {"Propose new timing", "Turn on V, enter the proposed BPM and BPI, and click Vote for Timing. The server determines the result.", Target::Vote, "Show Vote for Timing"},
    {"Send a message", "Turn on C to show Chat. Enter a message and press Enter or click Send. Use the Text menu to change the text size.", Target::Chat, "Show the chat message field"},
};
inline constexpr Step kRemote[] = {
    {"Find the participant and channel", "The Remote Receive panel groups tracks by participant. Collapse a group to see only its group strip, or open it to work on individual tracks.", Target::Receive, "Show Remote Receive"},
    {"Set monitoring and recording separately", "Use the cyan MONITOR controls for your listening mix. The orange RECORD controls set the track's contribution to your recording. AUD lets you listen to the record path."},
    {"Choose an output", "Use the gear button in the Remote Receive panel to open channel settings, then choose Mon Out for the track.", Target::None, {}, ChapterId::Record},
};
inline constexpr Step kRecording[] = {
    {"Choose capture outputs and start a take", "In the Record panel, select Session mix WAV, WAV stems or Keep RAW session. Choose a recording folder and WAV format, then start recording.", Target::Record, "Show Record"},
    {"Stop and recover a take", "Stop recording before leaving the session. If a capture was interrupted, use Recover Incomplete Recordings to review and finalize the partial take."},
    {"Export a RAW session", "Scroll down to the RAW NINJAM Session Exporter. Browse for or drop a .ninjam session folder, choose local or remote tracks, and set the output folder and WAV format before exporting.", Target::RawExport, "Show the RAW exporter"},
};
inline constexpr Step kWorkspace[] = {
    {"Arrange the rack", "Use Show / Hide Sections to choose which panels appear. The rail chevrons open or collapse individual panels. Drag the grip beside Local Sends or Remote Receive to change its width. Double-click it to fit the channels."},
    {"Zoom and use compact mode", "Use − and + beside the metronome to scale the interface. Compact mode hides the header and idle footer. Move the pointer to the top edge to reveal the header."},
    {"Check the header", "The header shows connection state and session timing. DAW I/O manages the plugin channel count. The metronome and recording controls are also available here.", Target::Io, "Show DAW I/O", ChapterId::GettingStarted},
};

inline constexpr std::array kChapters = {
    Chapter{"Getting Started", kGettingStarted},
    Chapter{"Local Sends", kInputs},
    Chapter{"Monitor Masters", kMonitors},
    Chapter{"Connect Session", kConnection},
    Chapter{"Chat / Vote", kChat},
    Chapter{"Remote Receive", kRemote},
    Chapter{"Record", kRecording},
    Chapter{"Header & Workspace", kWorkspace},
};

static_assert(kChapters.size() == static_cast<std::size_t>(ChapterId::Count));

}  // namespace mrninjam::ui::mixer::tutorial
