# Interval stutter investigation for 0.4.7

An offline macOS probe used the 0.4.6 receive and transmit code from
6ab946b. Two complete stereo Vorbis clips per interval came from saved RAW
audio at 44.1 kHz. The receiver ran at 48 kHz and the room timing was
128 BPM, 8 BPI (3.75 seconds). Eight local stereo WAV stems drove the
send encoders at the 128 kbps setting. Local monitoring and click were
muted to isolate remote output. The probe queued each next remote clip
in advance, discarded outgoing network messages and ran the codec worker,
client Run loop and timed audio callbacks on separate threads. No DAW
or server was required. Startup was excluded.

| Threaded replay | Empty transitions | Silent frames per affected transition |
| --- | --- | --- |
| 128 frames, eight stereo sends | 3/3 | 1280, 1280, 1408 |
| 128 frames, receive only | 0/3 | 0 |
| 512 frames, eight stereo sends | 3/3 | 512 |
| 128 frames, corrected stereo bitrate comparison alone | 3/3 | 512 |
| 128 frames, 4096 frames of advance decoding alone | 0/4 | 0 |

The probe checked missing Normal packets against actual zero output.
In a separate accelerated scheduling simulation, the symptom also occurred
at 44.1 kHz without resampling. These short runs isolate a failure mode.
They do not estimate its frequency in a full session.

## Mechanism

MrNinjamNJClient::Run holds pipeline_mutex during NJClient::Run. At each
boundary the pinned client finishes and reinitialises each local encoder.
For stereo it stores the adjusted bitrate (base plus one third) but later
compares it to the base rate. It discards the freshly reset encoder and
creates another. The probe counted eight new encoders every interval.

RenderLiveRemote needs the same lock. At 128 frames the worker normally
prepares 512 frames (10.7 ms) ahead. Run took 35.5–39.0 ms at the measured
boundaries. Correcting the comparison reduced that to 19.3–20.1 ms, still
too long. Longer advance decoding covered the stall in the experiment.
Before adopting any buffer change, check late arrivals, queue capacity,
channel count, tempo changes and latency. Check whether advancing
normal_cursor past missed frames without consuming the corresponding
decoder samples shifts playback for the rest of the interval.

Use generated audio for a permanent regression test. Keep private recordings,
host logs and local paths out of the repository.

## 0.4.7 local verification

The control thread now compares the effective stereo bitrate and releases
the decoder lock during private encoder work. Normal playback targets at
least 25 ms of preparation when queue capacity allows. The decoder waits
for the first audio clock and consumes overdue samples before resuming.

With RAW capture enabled at 48 kHz and 128 frames, six boundaries passed
without a remote underrun or local queue loss. All 48 completed local Ogg
clips (eight stereo sends over six intervals) had an end marker at exactly
180,000 frames. The automated connected pipeline test checks that unchanged
stereo settings reuse the encoder.

With recording off, four transitions per configuration passed at 44.1 and
48 kHz with 128 and 512 frame blocks. The captured left channel matched
exactly between buffer sizes near each transition at each rate. The local
48 kHz samples were clocked at the test rate for encoder load. A deliberate
62.5 ms worker pause at 48 kHz caused 1,792 missing frames, but the sampled
post-stall windows matched uninterrupted playback exactly. This checks
alignment after starvation. It does not guarantee glitch-free playback
under arbitrary stalls, network conditions or prolonged host load.
