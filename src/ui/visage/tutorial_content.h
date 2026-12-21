#pragma once

#include <array>
#include <span>
#include <string_view>

namespace mrninjam::ui::mixer::tutorial {

enum class Target {
  None, Connect, Browser, Beat, Vote, Chat, Masters, SendSettings, Receive, Record, RawExport, Io, LiveSend, AddSend, Recovery, Storage
};

enum class ChapterId {
  GettingStarted, Inputs, Monitors, Connection, Chat, Remote, Record, Workspace,
  FaderColours, CaptureOutputs, Count
};
inline constexpr auto kConceptsBegin = static_cast<std::size_t>(ChapterId::FaderColours);

struct Step {
  std::string_view title;
  std::string_view body;
  Target target = Target::None;
  std::string_view link;
  ChapterId related = ChapterId::Count;
  std::size_t related_step = 0;
  Target inline_target = Target::None;
  std::string_view inline_link{};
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
    {"Check DAW inputs and outputs", "Open DAW I/O to check the eight stereo pairs in each direction. Use 1/2 for the main input and 3/4 for the sidechain. Activate extra pairs in your DAW. Inactive routes stay selectable. Unreported means the DAW has not supplied a status. Check your DAW for cable connections.", Target::Io, "Show DAW I/O"},
    {"Add and route a send", "In the Local Sends panel, choose Add Send. Use a strip’s Settings tab to open its settings, or the panel gear to open all send settings. Check DAW Input and Mon Out, and enter a track name if useful.", Target::SendSettings, "Show Send Settings", ChapterId::Count, 0, Target::AddSend, "Add Send"},
    {"Set the outgoing level", "Raise the yellow SEND fader while playing and check the meter. ON includes the channel in your send. The cyan MONITOR controls set what you hear locally. All Sends shows the highest outgoing peak on each side across the separate sends, after the All Sends gain and pan. For example, two sends that both peak at −12 dBFS on the left give an All Sends left reading of −12 dBFS.", Target::None, {}, ChapterId::FaderColours},
    {"Adjust Live Send", "Drag the cyan triangle beside a SEND meter to turn down what compatible listeners hear. Drag to the bottom to mute, or double-click to reset to 0 dB. The link highlights All Sends, which applies the adjustment across your channels. The dim meter layer shows the audio sent for recording. The brighter layer shows the estimated level before the listener’s own monitor settings.", Target::None, {}, ChapterId::Count, 0, Target::LiveSend, "cyan triangle"},
    {"Choose a send mode", "Normal follows the room interval. Voice Chat sends as soon as possible. Session Mode follows your DAW timeline. Select a mode to apply it immediately.", Target::SendSettings, "Show Send Settings"},
    {"Play a Session Mode part", "Start the sender’s transport and play a part. Once the clips arrive, play through the same time range in the receiving DAW. Remote meters follow playback. Both timelines need matching positions. Neither participant needs to record.", Target::Receive, "Show Remote Receive"},
    {"Record a Session Mode part", "To include a received part in the session mix WAV, start recording and play through it in the receiving DAW. With transport stopped, incoming clips can still be saved but the part is silent in the mix. Replaying a section on the sender replaces that range and leaves the rest intact.", Target::Record, "Show recording options"},
    {"Session playback storage", "Received Session Mode clips are temporary, even with Keep RAW session off. Each instance follows its recording folder by default. Turn it off to choose a custom folder. Turn it back on to keep that path for later. Select either path to copy it. Use the folder buttons to change paths. Changes after the first clip apply when you reconnect. Disconnecting clears playback clips. After a crash, cleanup runs when that cache is used again. To keep a take, enable Keep RAW session and start recording before the performance.", Target::Storage, "Show playback storage"},
};
inline constexpr Step kMonitors[] = {
    {"Balance the room and your instrument", "In the Monitor Masters panel, adjust Local Monitor and Remote Return independently. These controls change your listening mix.", Target::Masters, "Show Monitor Masters", ChapterId::FaderColours},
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
    {"Set monitoring and recording separately", "Use the cyan MONITOR controls for your listening mix. The yellow RECORD controls set the track's contribution to your recording. AUD lets you listen to the record path.", Target::None, {}, ChapterId::FaderColours},
    {"Choose an output", "Open the track’s Settings tab and choose Mon Out. Use the panel gear to open all receive channel settings.", Target::None, {}, ChapterId::Record},
};
inline constexpr Step kRecording[] = {
    {"Choose capture outputs and start a take", "In the Record panel, select Session mix WAV, WAV stems or Keep RAW session. Choose a recording folder and WAV format, then start recording. The size below the folder includes mixes, WAV stems and RAW sessions, excluding temporary playback clips.", Target::Record, "Show Record", ChapterId::CaptureOutputs},
    {"Stop and recover a take", "After a crash or force quit, open Recover Incomplete Recordings in the Record panel. The list shows unfinished WAVs and missing remote stems that can be rebuilt from a saved session. Choose Recover Recording for one WAV, check boxes and use Recover Selected, or use Recover All. Results appear in the same list. If your take was saved elsewhere, use Scan folder… where available or check Recording Folder.", Target::None, {}, ChapterId::Count, 0, Target::Recovery, "Recover Incomplete Recordings"},
    {"Review the recovery results", "Use Open Folder beside a recovered file to find it. Remote stems go back into the original stem folder in the take’s WAV format. If a clip was missing or unreadable, the results show the time and reason directly under the affected stem. Recovery keeps the saved RAW session."},
    {"Export a RAW session", "Scroll down to the RAW NINJAM Session Exporter. Choose Open .ninjam folder… or drop a session folder into the exporter, choose local or remote tracks, and set the output folder and WAV format before exporting. If the export skips clips, Stem gaps.txt in the output folder lists the affected files, times, and reasons.", Target::RawExport, "Show the RAW exporter", ChapterId::CaptureOutputs, 2},
};
inline constexpr Step kWorkspace[] = {
    {"Arrange the rack", "Use Show / Hide Sections to choose which panels appear. The rail chevrons open or collapse individual panels. Drag the grip beside Local Sends or Remote Receive to change its width. Double-click it to fit the channels."},
    {"Zoom and use compact mode", "Use − and + beside the metronome to scale the interface. Compact mode hides the header and idle footer. Move the pointer to the top edge to reveal the header."},
    {"Check the header", "The header shows connection state and session timing. DAW I/O shows bus activation. If reports are incomplete, the count shows capacity for that direction. The metronome and recording controls are also available here.", Target::Io, "Show DAW I/O", ChapterId::GettingStarted},
};

inline constexpr Step kFaderColours[] = {
    {"Yellow controls the send or recording", "In the Local Sends panel, SEND sets the level you transmit to the room. In the Remote Receive panel, RECORD sets how much of that incoming channel goes into your recording.", Target::None, {}, ChapterId::Remote, 1},
    {"Cyan controls what you hear", "MONITOR changes the sound routed to your DAW for listening. Adjust it without changing the outgoing send or the remote recording level. Use AUD to listen to a channel's send or record path, then return to MON for your listening mix.", Target::Masters, "Show Monitor Masters", ChapterId::Monitors},
};
inline constexpr Step kCaptureOutputs[] = {
    {"Session mix WAV", "Save the session as a single WAV. Choose this when you want one file to listen back to or share.", Target::Record, "Show capture outputs"},
    {"WAV stems", "Local stems write to WAV during the take. For a connected take, MrNinjam saves remote clips during recording and renders them into WAV stems when you stop. For Session Mode, import the session-playback WAV alongside your local stems. It follows the receiving transport and RECORD level. The remote WAV contains incoming clips, even those received while stopped."},
    {"Keep RAW session", "WAV stems saves RAW clips during connected takes. Enable Keep RAW session to retain those clips after a successful export so you can export them again later.", Target::RawExport, "Show the RAW exporter", ChapterId::Record, 3},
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
    Chapter{"Fader colours", kFaderColours},
    Chapter{"Capture output formats", kCaptureOutputs},
};

static_assert(kChapters.size() == static_cast<std::size_t>(ChapterId::Count));

}  // namespace mrninjam::ui::mixer::tutorial
