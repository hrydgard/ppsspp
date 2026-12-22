PPSSPP - a fast and portable PSP emulator
=========================================

Created by Henrik Rydgård

Additional code by many contributors, see the Credits screen

Originally released under the GPL 2.0 (and later) in November 2012

Official website: https://www.ppsspp.org/

Discord: https://discord.gg/5NJB6dD

No BIOS file required to play, PPSSPP is an "HLE" emulator.  Default settings balance good compatibility and speed.

To contribute, see [Introduction to development](https://www.ppsspp.org/docs/development/getting-started). This page also includes our new AI policy.

Help with testing, investigating, or fixing bugs is always welcome.  See [the list of issues](https://github.com/hrydgard/ppsspp/issues).

For the latest source code, see [our GitHub page](https://github.com/hrydgard/ppsspp).

For documentation of all kinds (usage, reference, development), see the [documentation on the main website](https://www.ppsspp.org/docs)

For build instructions and other development tutorials, see [the wiki](https://github.com/hrydgard/ppsspp/wiki).

To download fresh development builds for Android, Windows and Mac, [go to the /devbuilds page](https://www.ppsspp.org/devbuilds)

For game compatibility, see [community compatibility feedback](https://report.ppsspp.org/games).

What's new in 2.0.2
-------------------

2.0.2 fixes more problems reported with 2.0 and 2.0.1, savestates from older versions that failed to load, and many crashes from Google Play reports.

- Game fixes
  - Fate/Unlimited Codes, Bleach: Heat the Soul 1 to 7, the Kamen Rider Climax Heroes games, Burnout Dominator and Crazy Taxi: Fare Wars no longer run at double speed in ad hoc multiplayer ([#23511], [#23514], [#23533])
  - God of War: Ghost of Sparta: no more dropped frames and one-frame glitches on characters in heavy scenes, like the streets of Sparta ([#23509])
  - Jeanne d'Arc runs at an even 30fps, or 60fps with "Limit framerate to 30 fps" off ([#23510])
  - Silent Hill: Shattered Memories: the flashlight fixed in more scenes ([#23566])
  - WWE SmackDown vs. Raw 2008 to 2011: fix crowd rendering ([#23556])
  - Miami Vice: The Game and Sonic Rivals: depth of field and bloom no longer turn into blocks with Texture filtering set to Nearest ([#23548])
  - Games that need a newer firmware than the one installed play their videos again ([#23588])
  - Games that use a slash in their savedata names can save again ([#23577])
  - Mobile Train Simulator: the clock, speed and distance show over the video ([#23555])

- Savestates
  - Savestates from older versions that failed to load now load, including states from 1.12, states saved during a video in 1.20, and states saved after a game closed its fonts ([#23527], [#23529], [#23545])
  - A savestate that fails to load no longer always claims to be from a newer version ([#23528])

- PSP firmware and XMB
  - New option to launch the XMB at startup, and `--xmb` as an alias for `--vsh` ([#23541])

- Multiplayer
  - The ad hoc server list shows server status, server screen shows player count and uptime ([#23540])
  - A notice when your MAC address can't be used in ad hoc, which kept other players from connecting to you. Half the addresses generated before 2020 have this problem ([#23576])

- Graphics
  - Move the flat screen stereo support out of Developer Tools. Add a new separation setting, and its own settings page. It now works on Metal too ([#23553], [#23563])
  - VR: 3D in MotorStorm: Arctic Edge and Ultimate Ghosts 'n Goblins, by lvonasek ([#23515])
  - GPU driver fixes: stray triangles across the screen on Mali with OpenGL ES 2.0, like in God of War: Ghost of Sparta ([#23560]), shaders failing to compile on Intel HD Graphics 2000 and 3000 with OpenGL ([#23571]), black holes in Tales of Phantasia on PowerVR with Vulkan ([#23583]), the sharp bilinear upscaling shader on Mali-400 ([#23577]), and older Intel, AMD and NVIDIA GPUs with Metal on Mac ([#23562])

- User interface
  - Cheats get an info button that shows what each line of a cheat does, and where in the game it writes ([#23532])
  - The game's start intro is no longer covered by the loading screen ([#23530])

- Platform support
  - Android
    - Remote ISO can serve a folder on an SD card again, and touch control vibration works on more phones ([#23530])
    - One UI fix, crash and ANR fixes from Google Play reports ([#23512], [#23513], [#23524], [#23525], [#23543], [#23561], [#23578])
  - Meta Quest: the regular (non-VR) build no longer shows a black window ([#23568])
  - libretro: controller vibration reaches the frontend, by MisaelVieira93 ([#23587])

What's new in 2.0.1
-------------------

2.0.1 fixes the most common problems reported with 2.0, many crashes from Google Play reports, and several slowdowns on phones.

- Game fixes
  - UNO: the cards are dealt again ([#23346])
  - Star Wars: The Force Unleashed: the ad hoc host no longer freezes on "Game Abandoned" at the end of a match ([#23433])
  - Monster Hunter Portable 2nd G: no longer loses the connection when fast-forwarding while searching for a Gathering Hall ([#23435])
  - Colin McRae Rally 2005 Plus: no longer stuck at normal speed (no fast-forward, no savestates) with networking on and no ad hoc server to connect to ([#23478])
  - Silent Hill: Shattered Memories: the left part of the screen is no longer unlit during door animations, and the flashlight no longer lights up the wall behind trees ([#23361], [#23419])
  - UFC Undisputed 2010 and SmackDown vs. Raw 2008: no more dark lines across the fighters' models ([#23466])
  - Infected: videos show properly again, and videos in Judie no Atelier are no longer stretched ([#23380])
  - The SBK Superbike games no longer complain about memory stick space, and can save ([#23409])
  - Dream Club: character outlines are no longer too wide ([#23391])
  - Gran Turismo: the picture no longer shakes. The game moved the camera by half a pixel every other frame, to blend into antialiasing on the PSP's slow LCD ([#23486])
  - Cars Race-O-Rama: no more white patches on the ground on Mali phones ([#23494])
  - Fixed crashes in PMP video playback ([#23367], [#23479]). Reverb is more accurate, and the same on all platforms ([#23445])

- Fonts, cheats and RetroAchievements
  - Game fonts are drawn by PPSSPP's own sceFont again instead of the game's copy of the real one, which moved the game's memory around. Cheats and RetroAchievements made with earlier versions (like in Gran Turismo) work again ([#23408]). The few games that need the real one still use it, and ours now picks the same fonts, and draws Korean text and text shadows like a PSP ([#23434])
  - The same fix for games that load the firmware's video library ([#23446])
  - RetroAchievements fixes: homebrew PBP hashing, and hardcore mode now also blocks the WebSocket debugger ([#23335])

- PSP firmware and XMB
  - Disc images in the current games folder show up in the XMB's game list, like with custom firmware ([#23461])
  - PS1 EBOOTs, including converted ones, can be launched from the XMB, and converted ones no longer hang with firmware 3.95 to 5.05 ([#23396])
  - Firmware 1.00 can boot the XMB ([#23341]). Firmware updaters are no longer started as games, and the install screen shows the installed firmware and can launch the XMB ([#23316])

- Performance
  - Fixed slowdowns in 2.0 on phones, in Wipeout Pure, God of War, Burnout Dominator and others ([#23384], [#23413]). Vulkan no longer uses centroid sampling, which slowed down many mid- and high-end phones ([#23379])
  - Fast memory is turned back on for everyone who had turned it off, since the CPU emulation is much slower without it. The setting moved to the developer settings ([#23441])
  - MotorStorm: Arctic Edge and MX vs. ATV Untamed are much faster at higher rendering resolutions ([#23395], [#23399]), and so is the blur in Dragon Ball Z: Tenkaichi Tag Team ([#23400])
  - OpenGL on Mali is much faster in games that copy the screen a lot, like God of War: Chains of Olympus and Jak and Daxter ([#23464], [#23465]). Curved surfaces are faster on Mali ([#23449])
  - Audio is mixed on the emulation thread by default, which is faster on phones ([#23416], [#23440])

- Graphics
  - New "3D camera hacks" settings, turned on per game: field of view scale and aspect ratio, for a wider view or a widescreen picture, and the camera offsets from VR (distance, up/down, left/right and tilt), which now work on all backends without a headset ([#23436], [#23448], [#23477], [#23493])
  - OpenGL fixes for GL 3.0-3.2 drivers (Panfrost), S3TC textures, and a hang creating framebuffers ([#23403], [#23406])
  - GPU driver workarounds: shader compile crashes and wrong colors on PowerVR in Vulkan ([#23417], [#23423]), MSAA speckles on Adreno 6xx ([#23373]). Mali-G1-Ultra is recognized for hardware texture scaling, by Gong-Mi ([#23393])
  - Texture packs and texture dumping no longer pick up PPSSPP's own dialog font ([#23330])

- Multiplayer
  - Ad hoc matching fixes, by dogo ([#23347], [#23348]). New ad hoc server: driftys aemu (India), by driftywinds ([#23332]). The ad hoc relay no longer crashes when it can't listen, or hangs on connection failures ([#23469])

- User interface
  - "Take screenshot" in the pause menu ([#23341]). Slider values can be typed with the system keyboard on Android ([#23382], [#23338]). Popups stay centered when the window is resized ([#23448]). Context menus scroll when they don't fit, and sit right below their button ([#23480])
  - A leftover assets folder from an older version no longer slows everything down ([#23371])

- Platform support
  - Android
    - On AYN devices, the game no longer goes to a second display that isn't there. A new "Play on this screen" button brings the game back from a TV ([#23314])
    - Choosing "Use App Private Data" on the first start no longer makes saving settings fail ([#23394])
    - Many crash and ANR fixes from Google Play reports ([#23368], [#23438], [#23456], [#23457], [#23459], [#23468], [#23491])
  - iOS and Mac
    - Fixed the startup crash on the iPad Air 2, and other problems on older GPUs ([#23337], [#23366], [#23455], [#23463])
    - Games in iCloud Drive are downloaded in the background before they start, and the iPad app can run in a window ([#23321]). Overlay image fixes on iOS ([#23350]). New macOS app icons ([#23429])
  - Windows: stays in fullscreen when minimized and restored ([#23370]). UWP: fixed crashes starting games on x64 ([#23339], [#23490]), and B on Xbox no longer exits the app ([#23450])
  - VR: fixed swapped eyes in Colin McRae Rally 2005, and a new setting to swap them ([#23372])
  - Nintendo Switch: fixed "Memory init failed" on some launches, by Davidkostanyan ([#23344])
  - libretro: shader caches are kept, by Baistus ([#23442])

- Other
  - Fixed memory corruption from damaged or crafted savedata, PARAM.SFO, PMF, PGF, ELF and CSO files. PS1 CHD images that store the track 1 pregap load correctly. A disc only installs its firmware updater automatically if the updater is encrypted and newer than the installed firmware ([#23475])

What's new in 2.0
-----------------

- Newly fully playable games
  - NFL Street 3: no longer hangs at the first autosave screen ([#22339])
  - Speedball 2 Evolution, plus the LocoRoco Midnight Carnival guide videos and other users of sceMp4 (needs an installed firmware, see below) ([#22252], [#22309])
  - Go!Edit: no more black screen after the title, and it can record video ([#22385])
  - God Eater 2 (v1.4): no longer crashes when a mission finishes loading ([#22254])
  - TOEIC Test Portable: no more white screen after the menu, and no more missing text ([#22377], [#22388])
  - Resistance: Retribution: no longer crashes after the angel boss in Bonn, so the game can be completed ([#22581])
  - Race Driver 2006: no more crashes and hangs before races in career and simulation modes ([#22327])
  - Machi: Unmei no Kousaten: no more unavoidable freeze on the third day ([#22309])
  - Tales of the World: Radiant Mythology 2: no more infinite loading when exiting to the map ([#22427])
  - Fushigi no Dungeon: Fuurai no Shiren 4 Plus (v3.10 update) now loads ([#22258])
  - Killzone: Liberation: the Chapter 5 DLC now works, installed straight from the official download ([#22565], [#22585])
  - The Chinese fan translations of Utawarerumono and Clannad now boot ([#22427], [#22432])
  - Metal Gear Solid: Peace Walker: no more black screen after the long comic-style cutscene ([#22634])
  - Fortix: no longer crashes at the title screen ([#23059])
  - Frontier Gate Boost+: no longer crashes after loading a save ([#23053])
  - Spider-Man 3: no longer crashes on some Android devices ([#23161]), and walls no longer turn red ([#23149])
  - Amagoushi no Yakata and its sequels: clicking in investigation mode works at higher rendering resolutions ([#22610], [#22883])
  - NHL 07: infrastructure mode no longer takes a minute to start, and no longer crashes on Android ([#23189])

- PSP firmware support
  - PSP firmware can now be installed from update files shipped on game discs, or from an updater EBOOT.PBP. This happens automatically on game launch if enabled ([#22124], [#22138], [#22278])
  - With firmware installed, the XMB (PSP main menu) can be booted, on all firmware versions ([#22126], [#22281], [#22495])
  - New Tools / PSP Firmware screen showing the installed firmware ([#22271])
  - Game fonts are now taken from the firmware when available, and sceFont and a number of other libraries now run as the real firmware code, improving font rendering ([#22230], [#22282])
  - Game updates in PKG format (like the ones for God Eater 2) can now be installed by simply opening them, no more need to patch ISOs ([#22258])
  - PS1 games can be played through the firmware's own PS1 emulator (POPS), both as PSN EBOOTs and straight from disc images (cue/bin, CHD and others), running on a new emulation of the PSP's Media Engine ([#22690], [#22705], [#22707], [#22710], [#22747])
  - In the XMB: UMD Video and UMD-PG discs play (also directly from the game list), UMD Music can be played from the XMB, and the Saved Data Utility, Camera, and music and video from the memory stick work ([#22714], [#22715], [#22740], [#22768], [#22903], [#23090], [#23126], [#23226]). The XMB can be launched from Recents and from an Android home screen shortcut ([#22774], [#23104])
  - Redump-style ISOs with several partitions load, including UMD Video discs, by Deterous ([#23234])
  - The ARK-5 custom firmware's XMB menus and ISO loader work, by LunaMoo and AndrewGDX ([#22787], [#23168], [#23169])
  - With firmware installed, the HOME screen and UI sounds can come from the firmware, by LunaMoo ([#22789], [#22807]). The firmware's message dialog and on-screen keyboard can optionally be used too (experimental) ([#23046])
  - Firmware installs are much faster ([#22665], [#22974]), and you get a warning if the installed firmware is for a different PSP model ([#22913])

- Video and audio
  - Video playback has been rebuilt: sceMpeg and sceMp4 now run the game's or firmware's own code on top of a new sceVideocodec implementation. This fixes video problems in many games, like Silent Hill Origins, Mega Man Powered Up, The Warriors, Valkyrie Profile, Taiko no Tatsujin and ATV Offroad Fury Pro ([#22286], [#22309], [#22299], [#22302], [#22306], [#22318])
  - More video fixes: Need for Speed: Shift ([#21907]), Ridge Racer 1+2 ([#21793]), Idolmaster Shiny Festa chapter select ([#21924]), Ys I & II pacing ([#22359]), Buzz! Master Quiz ([#22509]), SSX On Tour ([#22515])
  - sceAudio now models the real hardware buffering, fixing crackling in FMVs in Dirt 2 and F1 2009, and popping in several other games ([#22279], [#22498])
  - MP3 streaming has been reworked, fixing Beats custom soundtracks ([#22245]), and Crazy Taxi: Fare Wars custom music now works ([#22248])
  - Fixed the music in LocoRoco 2's MuiMui house ([#22391]), reverb tuning ([#22270]), Atrac3 and audio codec fixes ([#22371], [#22348], [#23015], [#23135])
  - New, less annoying PPSSPP UI sounds ([#23174]). Fixes for crackling with the smooth audio mixer ([#23167], [#23247], [#23253])
  - Games whose game list preview has its sound inside ICON1.PMF now play it, in sync with the video ([#23111])
  - "Force real clock sync" has been reworked and renamed "Low-latency CPU timing". It no longer spins a CPU core, and lowers audio and network latency ([#22838], [#23026])

- Multiplayer (ad hoc and infrastructure)
  - Ad hoc emulation has been reworked against new tests on pairs of real PSPs. Matching, discovery, game mode and timing now behave like the hardware, fixing NBA 2K13, Shaun White Snowboarding, Bomberman, Pangya: Fantasy Golf, Lumines, Kurohyou 2 and others ([#22835], [#22843], [#22844], [#22845], [#22846], [#22847], [#22848], [#22851], [#22891], [#22894], [#22994], [#23187], [#23195], [#23206])
  - New UDP (ENet) mode for the relay, for players with TCP connection problems, by Kethen ([#22549]). The built-in ad hoc server now includes a relay server ([#22831]), and the relay has lower latency ([#22864], [#22897]). New server: SWAENET ([#22755])
  - Infrastructure networking (sockets, DNS, access points) now behaves like the PSP's network stack ([#22823], [#22825], [#22826], [#22827], [#22828], [#22829], [#22892]). Recruiting by access point scan works in Metal Gear Solid: Portable Ops and Peace Walker ([#22961])

- CPU and kernel emulation
  - VFPU dot products and special functions (sin, cos, exp etc) are now bit-exact with the PSP, on all CPU backends. Reverse engineering work started by fp64 ([#21798], [#21815], [#22343], [#22345], [#22568]), and the exact dot products have been made fast on ARM64 and x86-64 ([#23163], [#23165], [#23192], [#23194], [#23196])
  - Fixed the vrnds instruction, which fixes smoke and explosions in Resistance: Retribution and the Syphon Filter games ([#22571])
  - All JITs are now IR-based. The old x86-64, ARM64 and ARM32 JITs have been removed ([#22563], [#22564]), and the IR JITs and interpreter have been optimized a lot ([#22357], [#22351], [#22579], [#22587]). The JIT also compiles faster, reducing stutter on slower devices ([#23035], [#23049])
  - Loading and unloading modules is much faster, which speeds up loading in many games ([#23036])
  - A new fuzzer checks that all the CPU backends behave identically, which found and fixed many subtle bugs ([#22551], [#22554], [#22555], [#22557], [#22558])
  - JIT bookkeeping no longer overwrites game code in PSP memory. This fixes games that read or check their own code, and the savestate crash in Harry Potter and the Goblet of Fire ([#22494])
  - Thread scheduling, wait timeouts, interrupts and callbacks now match the PSP's timing much more closely, backed by new hardware tests ([#22377], [#22378], [#22383], [#22395], [#22263])
  - Savedata and other utility dialogs: lifecycle fixes, and file I/O moved off the main thread for smoother saving ([#22339], [#22349]). Correct behavior with the memory stick removed ([#22508])
  - Module loading fixes ([#22111], [#22254], [#22427], [#22507])

- Graphics
  - The vertex transform, viewport and culling pipeline has been reworked to work like the PSP. This fixes problems in many games, such as Shadow of Destiny, Frontier Gate Boost+, Sengoku Cannon, Pursuit Force, Flatout: Head On, Crisis Core, NBA 2K13, N.O.V.A., Final Fantasy Type-0 and Hokuto no Ken: Raoh Gaiden ([#21715], [#21752])
  - Specular lighting is now correct, fixing Ridge Racer and others ([#22399]), and lighting on splines (Namco Museum Battle Collection) ([#22400])
  - Improved blending accuracy ([#22465]), framebuffer fixes in Silent Hill Origins and Warriors Orochi 2 ([#22466]), CLUT framebuffer fixes (Fate/Extra shadows) ([#22482])
  - The Tantalus games (Cars Race-O-Rama, MX vs ATV, SpongeBob) no longer get dark, and render properly at higher resolutions ([#22475], [#22483])
  - Display list calls now nest like on hardware, fixing colorless hit effects in Soul Calibur ([#22552])
  - Fixed player portraits in Everybody's Golf and Hot Shots Tennis ([#22501]), lock-on in Coded Arms: Contagion ([#22520], [#22523]), custom portraits in The Sims 2 ([#22341]), map preview in Worms: Battle Islands ([#22403]), text in Umineko Portable ([#22347])
  - More fixes: GTA sprite edges ([#21788], [#21804]), Ridge Racer lens flares ([#21825]), Metal Slug and Tokiden ([#21832]), Metal Gear Solid: Portable Ops ([#21831]), texture hash collisions ([#22388])
  - Draws that need special clipping now stay on hardware transform, which fixes depth fighting and saves CPU ([#22619], [#22936])
  - The flashlight in Silent Hill: Origins and Shattered Memories now works on the hardware renderers ([#23105], [#23137], [#23139], [#23156])
  - SOCOM: Fireteam Bravo 3 no longer gets very dark in mission 4, and its sky is smooth ([#23102], [#23145]). The lens flare in Split/Second no longer shows through buildings ([#23119])
  - MSAA no longer changes how blur and glow effects look ([#22638]). New "Limit framerate to 30 fps" setting, for games that misbehave at 60 ([#23012], [#23160])
  - Workarounds for GPU driver bugs on Adreno, Mali and PowerVR ([#22912], [#22919], [#23047], [#23146], [#23150], [#23152], [#23280])
  - Fixed stuck bloom in Kenka Banchou Bros ([#23177]), and lines along the terrain seams in MX vs ATV Reflex ([#23220]). Silent Hill: Origins save icons are no longer noise ([#23259])
  - Jackass: The Game is much faster on Vulkan ([#22547])
  - Less CPU spent on texture hashing ([#21808], [#22338]), and software depth rasterization (for lens flares in Wipeout, Syphon Filter etc) moved to a worker thread ([#22602])
  - The software renderer is now almost bit-exact with the PSP's GPU ([#22414], [#22435]), and is also much faster, close to twice as fast in heavy games on ARM ([#22433], [#22464], [#22486])
  - Hardware tessellation and hardware skinning have been removed, the CPU paths are now fast enough ([#21844], [#21921], [#22456]). The "Hardware transform" setting moved to Developer tools ([#22599])

- Other game fixes
  - MediEvil Resurrection: the dragon armour's fire breath works at 60fps ([#22617])
  - GTA: Vice City Stories: the hovercraft no longer gets stuck in "White Lies" ([#22618])
  - God of War: Ghost of Sparta: fixed endless fight in the Vortex ([#22524])
  - Crazy Taxi: Fare Wars (EU) no longer hangs ([#22327])
  - Syphon Filter: Logan's Shadow no longer crashes from explosion smoke at 60fps, and cutscenes and ladders in it and Dark Mirror work right at 60fps ([#22717], [#22754], [#23279])
  - Bejeweled 2 no longer randomly crashes after loading ([#22603]), Zuma aims properly with an analog stick ([#22731])
  - Activision Hits Remixed: the menus no longer run far too fast ([#22711]). MotoGP no longer complains about memory stick space ([#22979])
  - MX vs. ATV Untamed no longer crashes at boot without an installed firmware ([#22902]). Buzz! Quiz World question videos show ([#23071])

- User interface
  - A visual refresh with rounded corners and better layouts on large screens ([#22751], [#22760]). The settings have been reorganized into sub-pages, with much better search ([#22771], [#22779], [#22792])
  - New XMB-style list view in the game browser, now the default ([#22559], [#22968]). Icon size can be zoomed with Ctrl+wheel ([#22956]). Search also matches file names ([#22372])
  - Games can be compressed to CSO, or extracted to ISO, from the game screen, by LunaMoo ([#22616])
  - Save states are now saved and loaded on a background thread, so no more stutter ([#22667], [#22668]), and they can be given custom names ([#22290]). Loading a state can optionally ask for confirmation ([#21755])
  - Saves can be exported as zip files ([#23040])
  - Overlay (bezel) images can be drawn around the game, by LunaMoo ([#22718])
  - Gyro-stabilized tilt control, which can also drive the right analog stick ([#22706], [#22708]). The analog stick gesture can drive either stick ([#23103])
  - Download a cheat database with a single button ([#21682]), support for PSPAR (_M) cheat codes ([#22590])
  - Much better keyboard and controller navigation ([#22538]), with Tab/Shift+Tab support ([#22151])
  - The right analog stick is now mapped by default ([#21774], [#22220]). Advanced deadzone controls for analog sticks ([#21688]). Combo mappings no longer also trigger the single-button mappings they contain ([#22233])
  - Texture replacement now supports indexed (palettized) and luma-only textures, by LunaMoo ([#22574])
  - Notifications are hidden from screenshots ([#22503]), new bindable key for creating frame dumps ([#22469])
  - New languages: Khmer ([#21753]) and Norwegian Nynorsk ([#21839]), plus many translation updates, and most missing strings have been filled in ([#22809])

- Platform support
  - Windows
    - Vulkan now defaults to borderless fullscreen, which makes Auto HDR work. Exclusive fullscreen is still available ([#21616])
    - Fixes for surround-sound devices in WASAPI ([#21714], [#22023]), microphone capture through WASAPI ([#22491]), color emoji ([#21638])
    - The file browser can browse network shares ([#22749], [#22753])
  - Android
    - Audio now uses Oboe (AAudio), and follows output device changes ([#22485]). "Mix audio with other apps" is now implemented ([#21754]). TVs use OpenSL ES, fixing silent Bluetooth audio ([#22766]), and audio latency is lower ([#22889], [#23024])
    - Support for Android 17 ([#21836], [#22614]), many activity lifecycle fixes ([#22451], [#22454], [#22460], [#22487]), fixed RetroAchievements login input ([#22511])
    - TV mode: with a second display connected, the game plays there and the controls stay on the phone. Also on iOS through AirPlay ([#22728], [#22735], [#22738])
    - Custom Vulkan drivers can be used on Mali too, and new Turnip driver options ([#22810], [#22869])
    - Many crash and ANR fixes from Google Play reports ([#22654], [#22782], [#22817], [#22839])
  - Linux
    - Moved to SDL3 ([#21838]), Wayland is preferred when available ([#22238]), HTTPS support ([#22193]), microphone support ([#22459], [#22611]). Can be built for Wayland-only systems without X11, by hsyysy ([#23198])
    - Mixed-direction text (Arabic, Hebrew) is now rendered correctly ([#22608]). Games can be launched by dropping them on the window ([#22532])
    - The Qt frontend has been removed ([#22053])
    - The AppImage now includes PPSSPPHeadless ([#22733], [#22975]). HTTPS support on FreeBSD ([#22595])
  - iOS and Mac
    - New native Metal rendering backend ([#22659]). iOS now uses Metal only, and OpenGL and MoltenVK have been removed there ([#22034], [#22502], [#22980]). The minimum versions are now iOS 15 and macOS 12 ([#22452])
    - Microphone support on iOS ([#22490]), option to hide the status bar ([#22037]), Mac menu bar fixes ([#22346]), shortcuts use Cmd instead of Ctrl ([#22630])
  - VR
    - VR on Quest now runs on Vulkan, with both eyes drawn in a single pass. OpenGL VR has been removed ([#22934], [#23054]). VR settings are available in the pause menu ([#23260])
  - LoongArch64 and RISC-V: now built and tested on CI, with JIT updates ([#22314], [#22586], [#21730])
  - libretro: assorted fixes, including Vulkan fast-forward crashes ([#22160], [#22544], [#22605], [#21883]). Stereoscopic and VR support, by cscd98 ([#22761], [#23045]). The Switch core is now built from this tree instead of a 2022 fork ([#22153]), and there's a new Switch 2 core, by WizzardSK ([#23262])
  - Nintendo Switch: the standalone (non-libretro) build is back ([#23264], [#23268])

- Debugger
  - The WebSocket debugger is now documented, thread-safe and has many new features ([#21984], [#22051], [#22093])
  - Support for ELF line numbers and demangled C++ symbols ([#22113], [#22144], [#22163], [#22168]), many ImDebugger improvements ([#22048], [#22050], [#22112], [#22604])

- Other
  - A large number of security and robustness fixes, many found by code review and fuzzing ([#22008], [#22012], [#22014], [#22476], [#22939], [#22940], [#22944], [#22945], [#22946], [#22947])
  - Game crashes can be reported to the report server from the crash screen ([#23044])
  - RetroAchievements fixes ([#22398], [#22244]), and Rich Presence is shown in Discord, by MackdannyTwitch ([#23157])
  - FFmpeg is now built from source as part of PPSSPP, which makes the binary about 2MB smaller ([#22785])
  - Homebrew can use extra RAM without asking for it when emulating a PSP Slim ([#22387])

What's new in 1.20.4
--------------------
1.20.4 is an unusually big followup release, but given the new multiplayer developments, we need something to cover the longer gap to the future 1.21 (now 2.0). During this cycle, I've mostly focused on UX improvements.

- Ad-hoc
  - Support for "data.json" live status from adhoc relay servers ([#21496], [#21526])
  - RetroAchievements UI improvements around subsets ([#21536])
  - Assorted ad-hoc UI improvements ([#21530], [#21510])
  - Fixes for The Warriors ([#21464]) and Street Riders ([#21460]) in relay mode

- Texture upscaling
  - Fix old bug causing some textures to get stuck unscales on some hardware when using GPU texture upscaling ([#21533])
  - Improved performance of MMPX-adv upscaler ([#21555])
  - NNEDI3 and Spline36 GPU texture scaling ([#21527])

- Rendering fixes
  - Fix a bug in lens flare occlusion for the Syphon Filter games ([#21511])
  - Fix a bug in the software renderer ([#21648])
  
- Misc UI improvements
  - Instant type-to-search in game browser ([#21559], [#21565], [#21630])
  - Fix file picker problems on some Android devices (regression) ([#21614], [#21656])
  - Fix crash in text edit fields on Mac/iOS ([#21601])
  - PSP DVD prototypes can now load directly ([#21599], [#21601])
  - Cheat UI has been cleaned up and supports titles and comments natively ([#21590])
  - RetroAchievements subset display improvements ([#21536])
  - Basic deep link support on iOS ([#21615])
  - Soft keyboard has more symbols ([#21625])

- Other
  - Fix important (but mostly rare) crash bug affecting games that draw a lot ([#21669])
  - More plugin zip files can now auto-install ([#21556])
  - Pause on lost-focus on Linux ([#21517])
  - Frameskipping no longer breaks analog stick auto-rotation in GoW, however manual rotation still broken ([#21508])
  - Android: Restore "Landscape Auto" ([#21482]), the "Auto" screen rotation mode now overrides the user rotation lock ([#21507])
  - Contribution by lrzlin: Loongarch improvements ([#21499], [#21595])
  - Basic support for extracting ISO from 7zip files ([#21493])
  - Fix a bug that prevented loading certain texture packs ([#21491])
  - Fix music looping in Death JR ([#21490])
  - Hide the save-load indicator in the corner by default ([#21528])
  - Fix crash in the remote debugger, by Nemoumbra ([#21652])
  - Fix screenshot cropping bug ([#21665])
  - mfplat.dll is no longer required on Windows unless you need camera/microphone ([#21660])

What's new in 1.20.3
--------------------

- Fix issue preventing ad hoc relay servers from working when RetroAchievements are enabled on Windows ([#21420])
- Some ad hoc UI improvements ([#21432], [#21433])
- Fix crash/failure setting the background on iOS ([#21409])
- Fix logging to file ([#21412])
- Networking settings cleanup ([#21418])
- Some fixes for assorted rare crashes ([#21422])
- Fix issues when unpausing using a controller binding ([#21424]), DualSense Edge detection on Windows ([#21426])
- Fix missing savestate undo button ([#21425])
- MMPX texture upscaling algorithm has been restored, the new one has been improved ([#21376]) and renamed MMPX Advanced ([#21421])
- Fix support for custom game config for homebrew apps ([#21434])
- Improve insets handling on Android ([#21437])

What's new in 1.20.2
--------------------

- Improved server list for ad hoc multiplayer, dynamically updated and you can now add/remove entries ([#21326], [#21389], [#21351])
- Fix broken multitouch on iOS with OpenGL ([#21350])
- Ad hoc relay connection improvements ([#21352])
- Fix a lot of minor UI issues ([#21400], [#21362])
- Fix background image selection on Android ~~and iOS~~ ([#21345], [#21384], [#21371])
- Fix file permission issue on iOS ([#21374])
- Add a "hold" version of axis swap toggle ([#21357])
- Fix regression in Gripshift ([#21377])
- Fix crash on audio device switch on Windows ([#21341])
- Fix timing glitches in gamepad input on Windows ([#21393])
- And other assorted fixes.

What's new in 1.20
------------------

- User interface
  - New feature: Proper support for Portrait Mode UI - you can now rotate your phone to vertical mode, and things will mostly work fine! ([#21185], [#21044]...)
  - New feature: Separate touch controls and display layout configs for landscape/portrait, new default touch control layout for portrait mode
  - New feature: Upload files via HTTP from devices on the same network
  - Savestate count limit can now be configured ([#21112])
  - UI icons are now vector-based, making them look sharper on high-DPI screens ([#20824], [#20870])
  - Better handling of unsupported ISOs ([#21169], [#21166])
  - Misc: Improved text rendering, chat box improvements ([#20653]), PIC0 is now visible on the game screen ([#20686]), ([#20611]), rotation fixes ([#21145]), input fixes ([#21248]), fixes for XBox FullScreen Experience, background stretch ([#21211]), handle savedata in main game browser ([#21277]), Discord Presence improvement ([#21246])
  - Show ICON1.PMF on the game info screen ([#21303])

- Regression fixes
  - In 7th Dragon, voice-related crashes are fixed ([#20837])
  - Soundtrack is working again in Tony Hawk's Project 8 ([#20775])
  - Fix crash in StormBasic homebrew apps ([#20715])
  - Built-in songs in Beats work again ([#20662])
   - Fix adhoc in Syphon Filter games ([#20642])
  - Fix strange cutscene speedups in Power Stone 2 (Power Stone Collection) ([#2124])
  - Work around game bug to help more custom songs play again in GTA LCS ([#20692])

- Multiplayer
  - Support aemu relay servers for AdHoc multiplayer ([#21116], [#21271])

- Controller and touch screen input
  - Native support for DualSense ([#20580], [#20620], [#21191]), DualShock and Switch Pro ([#20647]) controllers on Windows - including tilt controls for DualSense and Switch Pro
  - Misc touch screen and controller mapping improvements ([#21195], [#21197], [#21258], [#21325])
  - Add simple virtual keyboard for text input for platforms that don't have one ([#21306])

- Graphics
  - Fixed multiple graphical effects in Tales of Phantasia X
  - Reworked the VSync setting to be more intuitive. It's now pretty much never a bad idea to turn it on.
  - Fixes for various glitches in Tales of Phantasia X ([#21173], [#21141], [#21205])
  - Some more framebuffer readback workarounds ([#20640], [#20631], [#20632])
  - MMPX upscaling enhancements by crashGG ([#20622], [#20541])
  - Huge rendering speedup in Brave Story ([#21151])
  - Fix rendering bug caused by CPU emulation bug in ATV Offroad Fury: Blazing Trails ([#21238])
  - Partially fix rendering problem in Mahjong Artifacts ([#21244]) and The Mystery of the Crystal Portal ([#21236])
  - Boost the GPU in Outrun 2006 to avoid unnecessary slowdowns ([#21304])

- Other game fixes
  - Fix savedata problem in Silent Hill: Shattered Memories ([#21294])

- Audio
  - Added "Smooth" playback mode, which evens out glitches (while adding a very small amount of latency)
  - Remove DirectSound support ([#20533]), add support for ultra-low-latency streams on WASAPI, available on some devices ([#20535])

- Platform support
  - Windows
    - D3D9 support has been removed ([#19951], [#20490])
    - ARM64 is now officially supported, and works great ([#20863])
    - Correct fullscreen mode in Xbox Fullscreen Experience ([#21189])
    - Assorted improvements ([#20778], [#20774])
  - Android
    - The minimum Android version has been raised for technical reasons, KitKat is no longer supported ([#19658])
    - Support for Android devices with 16KB page size. This is a technical change, required by Google Play, that unfortunately forced us to drop compatibility with the very oldest devices (Android < 5). ([#20788])
    - Shortcut widgets can now be created even if the app isn't running ([#20798])
    - Removed support for classic Moga controllers, these were only a thing on early Android ([#20762])
  - iOS
    - Add support for screen rotation
  - Linux
    - Loongarch improvements by lrzlin ([#20683], [#20644]) and KatyushaScarlet ([#20599], [#20594]), text rendering improvements ([#21163])
    - SDL fullscreen problems fixed ([#21300], more)
  - UWP
    - Migrate code base to C++/WinRT ([#21100])

- Debugger
  - ImDebugger improvements ([#20861], [#20779], [#20657], [#20637], [#20550], [#20523])
  - Websocket debugger fixes ([#20749])

- Other
  - RetroAchievements: Upgrade the support library with perf fixes ([#21081]), various fixes and improvements
  - Add workaround for infamous God of War crash ([#21148])
  - Fix assorted minor UI bugs ([#21042], ...)

What's new in earlier versions
------------------------------
See [history.md](history.md).

[comment]: # (LINK_LIST_BEGIN_HERE)
[#21185]: https://github.com/hrydgard/ppsspp/issues/21185 "Move controls up a bit in portrait mode, render fix of main screen buttons when held"
[#21044]: https://github.com/hrydgard/ppsspp/issues/21044 "Add convenient UI on the pause screen for changing/locking the screen orientation"
[#21112]: https://github.com/hrydgard/ppsspp/issues/21112 "Rework listing of savestates - a single scan operation instead of lots of File::Exists and GetFileInfo calls."
[#20824]: https://github.com/hrydgard/ppsspp/issues/20824 "Load UI atlas images from SVG"
[#20870]: https://github.com/hrydgard/ppsspp/issues/20870 "UI: Convert rendering to use premultiplied alpha"
[#21169]: https://github.com/hrydgard/ppsspp/issues/21169 "Make UMD_VIDEO discs with game data detect as games."
[#21166]: https://github.com/hrydgard/ppsspp/issues/21166 "Improve handling of the UMD VIDEO error case (no, we still don't support them)"
[#20653]: https://github.com/hrydgard/ppsspp/issues/20653 "Fix assorted interaction problems with the chat menu"
[#20686]: https://github.com/hrydgard/ppsspp/issues/20686 "PIC0 support"
[#20611]: https://github.com/hrydgard/ppsspp/issues/20611 "Show a tiny indicator in the top left of the screen when the game is saving or loading"
[#21145]: https://github.com/hrydgard/ppsspp/issues/21145 "Correct functionality of the display rotation control rotation."
[#21248]: https://github.com/hrydgard/ppsspp/issues/21248 "Control mapper refactor, allow unpausing using analog triggers if mapped"
[#21211]: https://github.com/hrydgard/ppsspp/issues/21211 "Background stretch: Only resort to crop to avoid extreme squishing of the image."
[#21277]: https://github.com/hrydgard/ppsspp/issues/21277 "Fix a rare savedata crash, handle savedata files better in the game browser"
[#21246]: https://github.com/hrydgard/ppsspp/issues/21246 "Reflect Gold status in Discord Rich Presence"
[#21303]: https://github.com/hrydgard/ppsspp/issues/21303 "Show ICON1.PMF videos on game info screen"
[#20837]: https://github.com/hrydgard/ppsspp/issues/20837 "Fix a load slowdown, possible fix for voices in 7th Dragon II"
[#20775]: https://github.com/hrydgard/ppsspp/issues/20775 "Tony Hawk's Project 8 Soundtrack features disabled after update"
[#20715]: https://github.com/hrydgard/ppsspp/issues/20715 "Fix typo in mono atrac initialization. Fixes crash in StormBasic homebrews"
[#20662]: https://github.com/hrydgard/ppsspp/issues/20662 "Atrac3+: Fix parsing for the AA3 file format"
[#20642]: https://github.com/hrydgard/ppsspp/issues/20642 "Disable the memcpy slicing thing (for HLE memcpys) in Syphon Filter games"
[#2124]: https://github.com/hrydgard/ppsspp/issues/2124 "Fixed a build error on non-win32 platfroms"
[#20692]: https://github.com/hrydgard/ppsspp/issues/20692 "GTA Liberty City Stories no longer plays custom AT3 music"
[#21116]: https://github.com/hrydgard/ppsspp/issues/21116 "Support adhoc relay from aemu to ppsspp"
[#21271]: https://github.com/hrydgard/ppsspp/issues/21271 "Fix FlatOut Head On in aemu_postoffice relay mode"
[#20580]: https://github.com/hrydgard/ppsspp/issues/20580 "Windows: Add basic native support for DualShock / DualSense"
[#20620]: https://github.com/hrydgard/ppsspp/issues/20620 "Control the LEDs on DualShock/DualSense gamepads"
[#21191]: https://github.com/hrydgard/ppsspp/issues/21191 "DualSense on Windows: Support Bluetooth control messages"
[#20647]: https://github.com/hrydgard/ppsspp/issues/20647 "Windows: Add basic native support for Switch Pro controllers"
[#21195]: https://github.com/hrydgard/ppsspp/issues/21195 "Touch controls: Don't fade out while buttons are being held"
[#21197]: https://github.com/hrydgard/ppsspp/issues/21197 "Split gesture control into left and right zones"
[#21258]: https://github.com/hrydgard/ppsspp/issues/21258 "Fix Driver 76 not creating adhoc sockets"
[#21173]: https://github.com/hrydgard/ppsspp/issues/21173 "Add workaround for Tales of Phantasia X flicker problem"
[#21141]: https://github.com/hrydgard/ppsspp/issues/21141 "Fix problem with block image copies within a framebuffer in Vulkan, misc fixes"
[#21205]: https://github.com/hrydgard/ppsspp/issues/21205 "Fix issue with destination rectangles with image block copies"
[#20640]: https://github.com/hrydgard/ppsspp/issues/20640 "Hook FB Readbacks in games"
[#20631]: https://github.com/hrydgard/ppsspp/issues/20631 "Hook framebuffer readback function in Never7, Ever17, and Remember11"
[#20632]: https://github.com/hrydgard/ppsspp/issues/20632 "Hook framebuffer readback function in Steins;Gate"
[#20622]: https://github.com/hrydgard/ppsspp/issues/20622 "enhance MMPX algorithm final part"
[#20541]: https://github.com/hrydgard/ppsspp/issues/20541 "enhance MMPX algorithm part 2"
[#21151]: https://github.com/hrydgard/ppsspp/issues/21151 "Brave Story: Hack to make the bloom effect run much more efficiently"
[#21238]: https://github.com/hrydgard/ppsspp/issues/21238 "Fix rare ARM64 JIT bug"
[#21244]: https://github.com/hrydgard/ppsspp/issues/21244 "Fix black background in Mahjong Artifacts, minor GE debugger improvement"
[#21236]: https://github.com/hrydgard/ppsspp/issues/21236 "Texturing fix, initial window size fix, etc"
[#21304]: https://github.com/hrydgard/ppsspp/issues/21304 "UI fixes, add GPU \"overclock\" for Outrun"
[#21294]: https://github.com/hrydgard/ppsspp/issues/21294 "Add compat flag to freeze reported file creation times. Helps Silent Hill: Shattered Memories"
[#20533]: https://github.com/hrydgard/ppsspp/issues/20533 "Windows: Remove DirectSound support"
[#20535]: https://github.com/hrydgard/ppsspp/issues/20535 "Add the new low-latency WASAPI backend, add audio device selection on Windows"
[#19951]: https://github.com/hrydgard/ppsspp/issues/19951 "Remove D3D9 support, to make future changes easier"
[#20490]: https://github.com/hrydgard/ppsspp/issues/20490 "Remove some D3D9 leftovers"
[#20863]: https://github.com/hrydgard/ppsspp/issues/20863 "Arm64 FP controlword support on Windows, plus TR fix"
[#21189]: https://github.com/hrydgard/ppsspp/issues/21189 "Rework fullscreen on Windows based on tests"
[#20778]: https://github.com/hrydgard/ppsspp/issues/20778 "Windows: More startup performance"
[#20774]: https://github.com/hrydgard/ppsspp/issues/20774 "Windows: Speed up startup"
[#19658]: https://github.com/hrydgard/ppsspp/issues/19658 "Add support for 16kb page size on Android"
[#20788]: https://github.com/hrydgard/ppsspp/issues/20788 "Android: Update to NDK 28"
[#20798]: https://github.com/hrydgard/ppsspp/issues/20798 "Android shortcuts: Fix so that setting icons work even if PPSSPP isn't running"
[#20762]: https://github.com/hrydgard/ppsspp/issues/20762 "Android: Remove support for Moga controllers"
[#20683]: https://github.com/hrydgard/ppsspp/issues/20683 "loongarch: Fix various IR JIT & VertexJIT bugs"
[#20644]: https://github.com/hrydgard/ppsspp/issues/20644 "loongarch: Implement Morph in VertexJIT & QuickTexHashLSX"
[#20599]: https://github.com/hrydgard/ppsspp/issues/20599 "Detect and enable LSX/LASX on LoongArch based on compiler predefined macros."
[#20594]: https://github.com/hrydgard/ppsspp/issues/20594 "Disable LASX on LoongArch64"
[#21163]: https://github.com/hrydgard/ppsspp/issues/21163 "SDL text drawer: Fix memory leak, add additional checks"
[#21300]: https://github.com/hrydgard/ppsspp/issues/21300 "Fix fullscreen bugs in SDL port."
[#20861]: https://github.com/hrydgard/ppsspp/issues/20861 "ImDebugger: Add a JIT viewer window"
[#20779]: https://github.com/hrydgard/ppsspp/issues/20779 "Add simple ParamSFO viewer to ImDebugger"
[#20657]: https://github.com/hrydgard/ppsspp/issues/20657 "Default to Vulkan on earlier Windows versions, show sceAac contexts in debugger"
[#20637]: https://github.com/hrydgard/ppsspp/issues/20637 "Use a TTF font for fixed-width text in the debugger"
[#20550]: https://github.com/hrydgard/ppsspp/issues/20550 "ImMemView: Refined the keyboard shortcuts."
[#20523]: https://github.com/hrydgard/ppsspp/issues/20523 "[ImMemView] Editable Memory"
[#20749]: https://github.com/hrydgard/ppsspp/issues/20749 "More debugger fixes"
[#21081]: https://github.com/hrydgard/ppsspp/issues/21081 "Update the rcheevos library to 1.12.2."
[#21148]: https://github.com/hrydgard/ppsspp/issues/21148 "Add workaround for infamous GoW crash"
[#21042]: https://github.com/hrydgard/ppsspp/issues/21042 "Setting out of game UI confirmation button to O makes both O and X into UI confirmation buttons"
[#21325]: https://github.com/hrydgard/ppsspp/issues/21325 "Controls: Add a setting for the threshold used to map analog stick inputs to digital buttons"
[#21306]: https://github.com/hrydgard/ppsspp/issues/21306 "Server list update, add virtual keyboard to PopupTextInputChoice"
[#21326]: https://github.com/hrydgard/ppsspp/issues/21326 "Adhoc server list: Show metadata"
[#21389]: https://github.com/hrydgard/ppsspp/issues/21389 "Adhoc server list work, add missing translations"
[#21351]: https://github.com/hrydgard/ppsspp/issues/21351 "Ad hoc server list refactor: Parse the server list from a json file"
[#21350]: https://github.com/hrydgard/ppsspp/issues/21350 "Fix multitouch in OpenGL mode on iOS. Oops."
[#21352]: https://github.com/hrydgard/ppsspp/issues/21352 "Handle adhoc relay connection a bit better"
[#21400]: https://github.com/hrydgard/ppsspp/issues/21400 "Fix minor UI centering issues and similar"
[#21362]: https://github.com/hrydgard/ppsspp/issues/21362 "More UI-related fixes"
[#21345]: https://github.com/hrydgard/ppsspp/issues/21345 "Fix image picker on Android, plus smoother fullscreen startup on Windows"
[#21384]: https://github.com/hrydgard/ppsspp/issues/21384 "Android background image selection: Scale down selected background image when too large"
[#21371]: https://github.com/hrydgard/ppsspp/issues/21371 "Various cleanups, iCloud fix"
[#21374]: https://github.com/hrydgard/ppsspp/issues/21374 "iOS: Preserve permissions to access files across runs"
[#21357]: https://github.com/hrydgard/ppsspp/issues/21357 "Add a \"hold\" version of the axis swap toggle. Often more convenient."
[#21377]: https://github.com/hrydgard/ppsspp/issues/21377 "Windows audio fix, Gripshift glitch workaround"
[#21341]: https://github.com/hrydgard/ppsspp/issues/21341 "Fix crash on audio device switch in Windows"
[#21393]: https://github.com/hrydgard/ppsspp/issues/21393 "Windows input optimizations"
[#21100]: https://github.com/hrydgard/ppsspp/issues/21100 "UWP: Migrate from C++/CX to C++/WinRT"
[#21420]: https://github.com/hrydgard/ppsspp/issues/21420 "Misc: Update aemu_postoffice, add confirmation dialog when creating game configs"
[#21409]: https://github.com/hrydgard/ppsspp/issues/21409 "Image picker on iOS: Fix crash, use a newer method that opens a lot quicker"
[#21412]: https://github.com/hrydgard/ppsspp/issues/21412 "Fix logging to file, assorted minor fixes"
[#21418]: https://github.com/hrydgard/ppsspp/issues/21418 "Networking settings: Some reordering and naming cleanup, link to quickstart guide"
[#21422]: https://github.com/hrydgard/ppsspp/issues/21422 "Fixes for some rarer crashes from Play reports"
[#21424]: https://github.com/hrydgard/ppsspp/issues/21424 "Fix control input issues when toggling the pause menu using a controller"
[#21425]: https://github.com/hrydgard/ppsspp/issues/21425 "Fix accidentally missing undo button on the savestate popup."
[#21376]: https://github.com/hrydgard/ppsspp/issues/21376 "enhance MMPX algorithm bug fixes and logic optimizations"
[#21421]: https://github.com/hrydgard/ppsspp/issues/21421 "Split MMPX texture upscaling shader into regular and advanced"
[#21426]: https://github.com/hrydgard/ppsspp/issues/21426 "Add detection of Dualsense Edge controllers on Windows, update README.md"
[#21432]: https://github.com/hrydgard/ppsspp/issues/21432 "Rename \"Hostname\" to \"Hostname or IP\" in adhoc server settings"
[#21433]: https://github.com/hrydgard/ppsspp/issues/21433 "Add a \"quick-edit\" button for the current server host/ip, if it's custom"
[#21434]: https://github.com/hrydgard/ppsspp/issues/21434 "Fix support for custom game configs for homebrews"
[#21437]: https://github.com/hrydgard/ppsspp/issues/21437 "Android: Handle inset adjustments on the C++ side, handle them better in the UI."
[#21496]: https://github.com/hrydgard/ppsspp/issues/21496 "Add live server status for servers supporting data.json"
[#21526]: https://github.com/hrydgard/ppsspp/issues/21526 "Fix json parsing bugs, add data.json for Relay Brasiliero"
[#21536]: https://github.com/hrydgard/ppsspp/issues/21536 "Show RA subsets on separate tabs"
[#21530]: https://github.com/hrydgard/ppsspp/issues/21530 "Pause screen network UI improvements"
[#21510]: https://github.com/hrydgard/ppsspp/issues/21510 "Chat popup improvements"
[#21464]: https://github.com/hrydgard/ppsspp/issues/21464 "fix the warriors in relay mode"
[#21460]: https://github.com/hrydgard/ppsspp/issues/21460 "fix street rider sending pdp packets using wrong pdp dst addresses in relay mode"
[#21533]: https://github.com/hrydgard/ppsspp/issues/21533 "Fix some textures getting stuck unscaled with GPU texture upscalers"
[#21555]: https://github.com/hrydgard/ppsspp/issues/21555 "MMPX_adv  algorithm bug fixes and logic optimizations"
[#21527]: https://github.com/hrydgard/ppsspp/issues/21527 "NNEDI3 and Spline36 GPU texture scaling"
[#21511]: https://github.com/hrydgard/ppsspp/issues/21511 "Depth raster: Handle triangles properly when backface culling is disabled"
[#21528]: https://github.com/hrydgard/ppsspp/issues/21528 "Hide the save/load indicator"
[#21556]: https://github.com/hrydgard/ppsspp/issues/21556 "Fix for auto-installing plugins from zip"
[#21517]: https://github.com/hrydgard/ppsspp/issues/21517 "Implement pause on lost focus on SDL"
[#21508]: https://github.com/hrydgard/ppsspp/issues/21508 "Analog stick autorotation now uses game timing"
[#21482]: https://github.com/hrydgard/ppsspp/issues/21482 "Restore the \"Landscape auto\" orientation mode"
[#21507]: https://github.com/hrydgard/ppsspp/issues/21507 "Android: Make the \"Auto\" rotation mode override user rotation lock (SENSOR mode)"
[#21499]: https://github.com/hrydgard/ppsspp/issues/21499 "loongarch: Implement excepetion handler and JIT bug fix"
[#21493]: https://github.com/hrydgard/ppsspp/issues/21493 "Initial 7z support"
[#21491]: https://github.com/hrydgard/ppsspp/issues/21491 "IniFile: Disallow section headers from starting at other line offsets than the start"
[#21490]: https://github.com/hrydgard/ppsspp/issues/21490 "Atrac3: Allow sending 0xFFFFFFFF as data size (Death JR music looping)"
[#21625]: https://github.com/hrydgard/ppsspp/issues/21625 "Soft keyboard work, checkboxes to enable/disable control input sources"
[#21615]: https://github.com/hrydgard/ppsspp/issues/21615 "Add deep link support on iOS"
[#21614]: https://github.com/hrydgard/ppsspp/issues/21614 "Use a proxy activity for Android file pickers, simplify handling of Vblank events"
[#21601]: https://github.com/hrydgard/ppsspp/issues/21601 "Mac/iOS: Crash and logic fixes for special characters in TextEdit"
[#21599]: https://github.com/hrydgard/ppsspp/issues/21599 "Support loading PSP prototype DVD-R disc dumps directly"
[#21590]: https://github.com/hrydgard/ppsspp/issues/21590 "UI improvements: CwCheat titles/comments, easier to scroll tabs"
[#21559]: https://github.com/hrydgard/ppsspp/issues/21559 "UI: Instant type-to-search in game browsers"
[#21565]: https://github.com/hrydgard/ppsspp/issues/21565 "Improve search to support full-width chars and to clear search on navigation"
[#21630]: https://github.com/hrydgard/ppsspp/issues/21630 "Refactor type-to-search code for reuse, use in cheats dialog"
[#21595]: https://github.com/hrydgard/ppsspp/issues/21595 "loongarch: Fix Jit_WeightsU16Skin in VertexDecoderLoongArch64.cpp"
[#21648]: https://github.com/hrydgard/ppsspp/issues/21648 "Remove 2 cases for fast path for soft gpu"
[#21656]: https://github.com/hrydgard/ppsspp/issues/21656 "Fix the java exception reporting for Android file picker errors, fix some search issues"
[#21669]: https://github.com/hrydgard/ppsspp/issues/21669 "Add \"allocation slack\" to our pushbuffers. Fixes a memory overwrite bug"
[#21652]: https://github.com/hrydgard/ppsspp/issues/21652 "Critical bug in the remote debugger"
[#21665]: https://github.com/hrydgard/ppsspp/issues/21665 "Raw screenshot cropping fix"
[#21660]: https://github.com/hrydgard/ppsspp/issues/21660 "Remove the mfplat.dll hard dependency (now fully dynamic)."
[#21616]: https://github.com/hrydgard/ppsspp/issues/21616 "Windows Vulkan: default to borderless fullscreen, add exclusive option"
[#21638]: https://github.com/hrydgard/ppsspp/issues/21638 "Windows text drawing: Use the D2D code from the UWP port so we can have color emoji"
[#21682]: https://github.com/hrydgard/ppsspp/issues/21682 "Add simple way to download cheat databases"
[#21688]: https://github.com/hrydgard/ppsspp/issues/21688 "Add Steam Input-style advanced deadzone controls to analog calibration"
[#21714]: https://github.com/hrydgard/ppsspp/issues/21714 "Wasapi improvements: Improve multi-channel mix, fix buffer allocation issue"
[#21715]: https://github.com/hrydgard/ppsspp/issues/21715 "Viewport and culling total rework"
[#21730]: https://github.com/hrydgard/ppsspp/issues/21730 "Add a CrossSIMD loongarch64 LSX implementation."
[#21752]: https://github.com/hrydgard/ppsspp/issues/21752 "Clean out NaNs and INFs from PosFloat vertex coordinates"
[#21753]: https://github.com/hrydgard/ppsspp/issues/21753 "Add Khmer language, contributed by Chhe Borin"
[#21754]: https://github.com/hrydgard/ppsspp/issues/21754 "Implement the \"Mix audio with other apps\" setting on Android."
[#21755]: https://github.com/hrydgard/ppsspp/issues/21755 "Add load state confirmation setting"
[#21774]: https://github.com/hrydgard/ppsspp/issues/21774 "Add default mappings for the right stick to many of our default keymaps"
[#21788]: https://github.com/hrydgard/ppsspp/issues/21788 "GTA sprite fix: Detect sprites, clip them slightly to avoid filtering artifacts"
[#21793]: https://github.com/hrydgard/ppsspp/issues/21793 "Fix muti ringbuffer structures for mpeg By Gemini in Android Studio"
[#21798]: https://github.com/hrydgard/ppsspp/issues/21798 "Implement (hopefully) accurate vdot instruction"
[#21804]: https://github.com/hrydgard/ppsspp/issues/21804 "Fix SpriteBorderFix problem in GTA, disable anisotropic filtering for flat draws"
[#21808]: https://github.com/hrydgard/ppsspp/issues/21808 "Texture cache: Smarter re-hashing of textures"
[#21815]: https://github.com/hrydgard/ppsspp/issues/21815 "Implement (hopefully) bitwise-exact vmul/vdiv"
[#21825]: https://github.com/hrydgard/ppsspp/issues/21825 "Fix the ugly line on Ridge Racer lens flares"
[#21831]: https://github.com/hrydgard/ppsspp/issues/21831 "Apply compat settings for TOS: FVE and Metal Gear Solid: Portable Ops"
[#21832]: https://github.com/hrydgard/ppsspp/issues/21832 "Another round of compat.ini tweaks"
[#21836]: https://github.com/hrydgard/ppsspp/issues/21836 "Implement support for Android 17 behavior changes"
[#21838]: https://github.com/hrydgard/ppsspp/issues/21838 "Port from SDL2 to SDL3"
[#21839]: https://github.com/hrydgard/ppsspp/issues/21839 "Add Norwegian Nynorsk (nn_NO) translation"
[#21844]: https://github.com/hrydgard/ppsspp/issues/21844 "Delete the \"Hardware tessellation\" feature."
[#21883]: https://github.com/hrydgard/ppsspp/issues/21883 "libretro: fix audio buffer data race and >1024-frame sample pushes"
[#21907]: https://github.com/hrydgard/ppsspp/issues/21907 "Rebase danzel's fix/mpeg-position, fix savestate issue"
[#21921]: https://github.com/hrydgard/ppsspp/issues/21921 "Remove hardware skinning (second try)"
[#21924]: https://github.com/hrydgard/ppsspp/issues/21924 "Fix MpegDemux by Gemini"
[#21984]: https://github.com/hrydgard/ppsspp/issues/21984 "Document and improve the websocket debugger (AI code by Claude)"
[#22008]: https://github.com/hrydgard/ppsspp/issues/22008 "Vulnerability fixes 1/3"
[#22012]: https://github.com/hrydgard/ppsspp/issues/22012 "Vulnerability fixes (2/3)"
[#22014]: https://github.com/hrydgard/ppsspp/issues/22014 "Vulnerability fixes (3/3)"
[#22023]: https://github.com/hrydgard/ppsspp/issues/22023 "WASAPI (Windows audio): Fix a 5.1 bug, fix a bunch more smaller bugs"
[#22034]: https://github.com/hrydgard/ppsspp/issues/22034 "Remove OpenGL support on iOS"
[#22037]: https://github.com/hrydgard/ppsspp/issues/22037 "Add setting to hide/show the status bar on iOS"
[#22048]: https://github.com/hrydgard/ppsspp/issues/22048 "ImDebugger: Lift it out of the EmuScreen"
[#22050]: https://github.com/hrydgard/ppsspp/issues/22050 "ImDebugger menu update, bugfixes"
[#22051]: https://github.com/hrydgard/ppsspp/issues/22051 "Refactor the websocket debug interface to be thread-safe, remove \"macro ops\" in disasm"
[#22053]: https://github.com/hrydgard/ppsspp/issues/22053 "Delete all support for Qt"
[#22093]: https://github.com/hrydgard/ppsspp/issues/22093 "More websocket debugger features, per-module symbol maps"
[#22111]: https://github.com/hrydgard/ppsspp/issues/22111 "Honor a module's declared segment alignment when allocating it"
[#22112]: https://github.com/hrydgard/ppsspp/issues/22112 "Debugger features: Assemble instruction popup in Im, add Run-to-here-next-frame, report breakpoint hits"
[#22113]: https://github.com/hrydgard/ppsspp/issues/22113 "Add support for ELF line numbers in debugger"
[#22124]: https://github.com/hrydgard/ppsspp/issues/22124 "PSAR file format support: Automatic unpacking of firmware updates"
[#22126]: https://github.com/hrydgard/ppsspp/issues/22126 "Boot the VSH (XMB) through HLE"
[#22138]: https://github.com/hrydgard/ppsspp/issues/22138 "Allow auto-installing firmware from EBOOT.PBP firmware updates"
[#22144]: https://github.com/hrydgard/ppsspp/issues/22144 "Debugger: Demangle C++ symbol names when loading ELF symbols"
[#22151]: https://github.com/hrydgard/ppsspp/issues/22151 "UI: Add tab navigation"
[#22160]: https://github.com/hrydgard/ppsspp/issues/22160 "Handle libretro Vulkan sync index changes at runtime"
[#22163]: https://github.com/hrydgard/ppsspp/issues/22163 "Symbol demangling: add CodeWarrior and SN Systems symbol demanglers"
[#22168]: https://github.com/hrydgard/ppsspp/issues/22168 "More symbol demangling"
[#22193]: https://github.com/hrydgard/ppsspp/issues/22193 "Enable HTTPS on Linux, through naett's libcurl backend"
[#22220]: https://github.com/hrydgard/ppsspp/issues/22220 "Assorted easy fixes for 1.21"
[#22230]: https://github.com/hrydgard/ppsspp/issues/22230 "Install sceFont fonts off the disc when we don't have them in the NAND folder"
[#22233]: https://github.com/hrydgard/ppsspp/issues/22233 "Don't fire single-button mappings while a combo using them is held"
[#22238]: https://github.com/hrydgard/ppsspp/issues/22238 "SDL: Prefer Wayland when we're in a Wayland session"
[#22244]: https://github.com/hrydgard/ppsspp/issues/22244 "Don't load RAIntegration from an install we can't write to"
[#22245]: https://github.com/hrydgard/ppsspp/issues/22245 "sceMp3: Stream buffering fixes"
[#22248]: https://github.com/hrydgard/ppsspp/issues/22248 "sceIo: generate and resolve FAT 8.3 short names"
[#22252]: https://github.com/hrydgard/ppsspp/issues/22252 "Run the real libmp4.prx/mp4msv.prx instead of our sceMp4 HLE, optionally. Fixes Speedball"
[#22254]: https://github.com/hrydgard/ppsspp/issues/22254 "Fix type-B relocations losing the shared lo16 between two HI16s"
[#22258]: https://github.com/hrydgard/ppsspp/issues/22258 "PKG install support"
[#22263]: https://github.com/hrydgard/ppsspp/issues/22263 "Hardware verified HLE fixes"
[#22270]: https://github.com/hrydgard/ppsspp/issues/22270 "Reverb effect tuning"
[#22271]: https://github.com/hrydgard/ppsspp/issues/22271 "Add a Tools/PSP Firmware screen, improve compat with older firmwares"
[#22278]: https://github.com/hrydgard/ppsspp/issues/22278 "Auto-install PSP firmware from game updaters on game launch"
[#22279]: https://github.com/hrydgard/ppsspp/issues/22279 "sceAudio: model the real buffering, so contending threads get told BUSY"
[#22281]: https://github.com/hrydgard/ppsspp/issues/22281 "Boot to XMB on all (probably) firmware versions"
[#22282]: https://github.com/hrydgard/ppsspp/issues/22282 "Run sceFont, sceDeflt, and a bunch more libraries directly without HLE"
[#22286]: https://github.com/hrydgard/ppsspp/issues/22286 "Implement sceVideocodec, run sceMpeg as LLE on top (controlled by DisableHLE)"
[#22290]: https://github.com/hrydgard/ppsspp/issues/22290 "Custom names for save states"
[#22299]: https://github.com/hrydgard/ppsspp/issues/22299 "More fixes for real sceMpeg on top of sceVideocodec (DisableHLE)"
[#22302]: https://github.com/hrydgard/ppsspp/issues/22302 "Even more fixes for real sceMpeg"
[#22306]: https://github.com/hrydgard/ppsspp/issues/22306 "Various fixes to sceMpeg LLE and sceMp3 LLE"
[#22309]: https://github.com/hrydgard/ppsspp/issues/22309 "New default: sceMpeg and sceMp4 now run as LLE (DisableHLE)"
[#22314]: https://github.com/hrydgard/ppsspp/issues/22314 "Loongarch64 and RiscV: Try to make these viable by adding cross builds"
[#22318]: https://github.com/hrydgard/ppsspp/issues/22318 "More sceMpeg fixes"
[#22327]: https://github.com/hrydgard/ppsspp/issues/22327 "Claude code review: Rework sceGe"
[#22338]: https://github.com/hrydgard/ppsspp/issues/22338 "Video texture tracking and avoiding hashing"
[#22339]: https://github.com/hrydgard/ppsspp/issues/22339 "sceUtility lifecycle fixes, GameSharing placeholder, headless fixes"
[#22341]: https://github.com/hrydgard/ppsspp/issues/22341 "Add ForceEnableGPUReadback compat By Gemini"
[#22343]: https://github.com/hrydgard/ppsspp/issues/22343 "VFPU: Replace fp64's correction tables with accurate implementation of special functions"
[#22345]: https://github.com/hrydgard/ppsspp/issues/22345 "Use the new VFPU special-function implementations globally"
[#22346]: https://github.com/hrydgard/ppsspp/issues/22346 "MacOSX: Menubar fixes, compile warning fix"
[#22347]: https://github.com/hrydgard/ppsspp/issues/22347 "Fix stale glyphs in swizzled CLUT4 atlases"
[#22348]: https://github.com/hrydgard/ppsspp/issues/22348 "Atrac: Write decoded samples when sceAtracDecodeData returns, not when called"
[#22349]: https://github.com/hrydgard/ppsspp/issues/22349 "sceUtility: Move all save/load file I/O to be off the main thread, assorted fixes"
[#22351]: https://github.com/hrydgard/ppsspp/issues/22351 "JIT function-call optimizations"
[#22357]: https://github.com/hrydgard/ppsspp/issues/22357 "IR interpreter optimizations"
[#22359]: https://github.com/hrydgard/ppsspp/issues/22359 "Video pacing investigation: Fix Ys I&II pacing by adding a cost model for video blits"
[#22371]: https://github.com/hrydgard/ppsspp/issues/22371 "sceAudiocodec and sceVideocodec timing and Atrac3+ fixes"
[#22372]: https://github.com/hrydgard/ppsspp/issues/22372 "Game browser search: also match the filename, minus extension"
[#22377]: https://github.com/hrydgard/ppsspp/issues/22377 "PSP kernel: Callback fixes"
[#22378]: https://github.com/hrydgard/ppsspp/issues/22378 "Claude hardware testing: Interrupt waits"
[#22383]: https://github.com/hrydgard/ppsspp/issues/22383 "Fixes after hardware scheduling tests by Claude"
[#22385]: https://github.com/hrydgard/ppsspp/issues/22385 "Fix Go!Edit camera hang, and some other related issues"
[#22387]: https://github.com/hrydgard/ppsspp/issues/22387 "Expose extra ram to homebrew apps if Slim model is emulated"
[#22388]: https://github.com/hrydgard/ppsspp/issues/22388 "Update xxhash to v0.8.4, use XXH3 for texture hashing"
[#22391]: https://github.com/hrydgard/ppsspp/issues/22391 "Atrac3: Correct the decoder setup for mono streams (fixes LocoRoco 2 MuiMui house music)"
[#22395]: https://github.com/hrydgard/ppsspp/issues/22395 "Claude hardware testing: Thread timing improvements"
[#22398]: https://github.com/hrydgard/ppsspp/issues/22398 "Claude code review: RetroAchievements"
[#22399]: https://github.com/hrydgard/ppsspp/issues/22399 "Correct the specular lighting math: Fix view vector, use Mitchell approximation"
[#22400]: https://github.com/hrydgard/ppsspp/issues/22400 "Spline lighting fixes"
[#22403]: https://github.com/hrydgard/ppsspp/issues/22403 "Add Worms to compat by Gemini"
[#22414]: https://github.com/hrydgard/ppsspp/issues/22414 "SoftGPU: Make it mostly bit exact vs PSP hardware"
[#22427]: https://github.com/hrydgard/ppsspp/issues/22427 "Module start/stop threads: 0x1000 default stack for kernel modules"
[#22432]: https://github.com/hrydgard/ppsspp/issues/22432 "Add some kernel NIDs and sceReg write overlay by Zcode"
[#22433]: https://github.com/hrydgard/ppsspp/issues/22433 "SoftGPU: Improve threading"
[#22435]: https://github.com/hrydgard/ppsspp/issues/22435 "SoftGPU: Implement depth swizzle (address translation), also for CPU access"
[#22451]: https://github.com/hrydgard/ppsspp/issues/22451 "Android: Replace JavaGL init with EGL"
[#22452]: https://github.com/hrydgard/ppsspp/issues/22452 "OpenGL and Vulkan rendering fixes on MacOS, upgrade MoltenVK, raise iOS/Mac min versions"
[#22454]: https://github.com/hrydgard/ppsspp/issues/22454 "More Android activity lifecycle fixes"
[#22456]: https://github.com/hrydgard/ppsspp/issues/22456 "SIMD-optimize splines and beziers"
[#22459]: https://github.com/hrydgard/ppsspp/issues/22459 "SDL: Add microphone capture and device selection"
[#22460]: https://github.com/hrydgard/ppsspp/issues/22460 "Android: Handle more activity config changes manually"
[#22464]: https://github.com/hrydgard/ppsspp/issues/22464 "SoftGPU: Render in 4x1 spans instead of 2x2 quads, like the PSP. Optimize span functions with templating"
[#22465]: https://github.com/hrydgard/ppsspp/issues/22465 "HW backends: Improve accuracy of blending"
[#22466]: https://github.com/hrydgard/ppsspp/issues/22466 "HW backends: Various framebuffer fixes"
[#22469]: https://github.com/hrydgard/ppsspp/issues/22469 "Add bindable key to create frame dumps, allow headless to save high-res screenshots"
[#22475]: https://github.com/hrydgard/ppsspp/issues/22475 "Tantalus games: Fix brightness, fix vertical stripes"
[#22476]: https://github.com/hrydgard/ppsspp/issues/22476 "Two security fixes by acts-1631, and more found by Claude"
[#22482]: https://github.com/hrydgard/ppsspp/issues/22482 "HW backends: A number of fixes to CLUT framebuffer texturing"
[#22483]: https://github.com/hrydgard/ppsspp/issues/22483 "Further improve the Tantalus games"
[#22485]: https://github.com/hrydgard/ppsspp/issues/22485 "Android: Replace OpenSL ES audio with Oboe"
[#22486]: https://github.com/hrydgard/ppsspp/issues/22486 "SoftGPU: Do an optimization pass on x86-64 too"
[#22487]: https://github.com/hrydgard/ppsspp/issues/22487 "Android lifecycle fixes, file sharing support (unused)"
[#22490]: https://github.com/hrydgard/ppsspp/issues/22490 "Add iOS microphone support"
[#22491]: https://github.com/hrydgard/ppsspp/issues/22491 "Windows: Capture the microphone through WASAPI instead of Media Foundation"
[#22494]: https://github.com/hrydgard/ppsspp/issues/22494 "JIT shadow block map: Keep JIT block entries and replacement hooks out of PSP memory"
[#22495]: https://github.com/hrydgard/ppsspp/issues/22495 "VSH: Launch unsigned homebrew from the XMB, on every firmware version"
[#22498]: https://github.com/hrydgard/ppsspp/issues/22498 "sceAudio rescheduling fix"
[#22501]: https://github.com/hrydgard/ppsspp/issues/22501 "Everybody's Golf/Tennis: Fix player portraits"
[#22502]: https://github.com/hrydgard/ppsspp/issues/22502 "iOS: Remove last remains of OpenGL support, unify sideload and App Store builds"
[#22503]: https://github.com/hrydgard/ppsspp/issues/22503 "Hide all notifications except achievements on screenshots, add Debugger menu item on Mac"
[#22507]: https://github.com/hrydgard/ppsspp/issues/22507 "sceKernelLoadModule: Put the module in memory when the wait ends (fixes SOCOM FTB2 EU)"
[#22508]: https://github.com/hrydgard/ppsspp/issues/22508 "Savedata, sceIo: Behave like hardware with the memory stick removed"
[#22509]: https://github.com/hrydgard/ppsspp/issues/22509 "Upload video frames written partway into a framebuffer. Fixes Buzz Master Quiz videos"
[#22511]: https://github.com/hrydgard/ppsspp/issues/22511 "Claude code review: Android inputbox fixes"
[#22515]: https://github.com/hrydgard/ppsspp/issues/22515 "SSX On Tour: Recognize the game's memcpy, so its videos show"
[#22520]: https://github.com/hrydgard/ppsspp/issues/22520 "Coded Arms Contagion: Add readback hock for lock-on, fix other readback issues"
[#22523]: https://github.com/hrydgard/ppsspp/issues/22523 "Add AccurateSplines compat flag, enable for Coded Arms"
[#22524]: https://github.com/hrydgard/ppsspp/issues/22524 "Fix gow vortex patch by making sure changed register value get's used"
[#22532]: https://github.com/hrydgard/ppsspp/issues/22532 "SDL: Boot a file dropped onto the window"
[#22538]: https://github.com/hrydgard/ppsspp/issues/22538 "UI: Switch to a much nicer \"beam algorithm\" for kb/controller UI navigation"
[#22544]: https://github.com/hrydgard/ppsspp/issues/22544 "Libretro core fixes"
[#22547]: https://github.com/hrydgard/ppsspp/issues/22547 "Vulkan: Batch Jackass' tiled in-place postprocess"
[#22551]: https://github.com/hrydgard/ppsspp/issues/22551 "CPU equivalence 1/6: CPUEquivalence fuzzer, and the crashes and wrong code it found"
[#22552]: https://github.com/hrydgard/ppsspp/issues/22552 "GE: Nest CALLs only two deep, like the hardware"
[#22554]: https://github.com/hrydgard/ppsspp/issues/22554 "CPU equivalence 2/6: Run every core in the guest's rounding mode and flush-to-zero"
[#22555]: https://github.com/hrydgard/ppsspp/issues/22555 "CPU equivalence 3/6: Decode shift and Allegrex bit op encodings as the PSP does"
[#22557]: https://github.com/hrydgard/ppsspp/issues/22557 "CPU equivalence 5/6: vmin/vmax ordering, vmfvc and vcmov fixes"
[#22558]: https://github.com/hrydgard/ppsspp/issues/22558 "CPU equivalence 6/6: ARM32 JIT fixes, and the docs"
[#22559]: https://github.com/hrydgard/ppsspp/issues/22559 "Game browser: Add a more XMB-like list format, make default"
[#22563]: https://github.com/hrydgard/ppsspp/issues/22563 "Remove the legacy (non-IR) x86-64 and ARM64 JITs"
[#22564]: https://github.com/hrydgard/ppsspp/issues/22564 "ARM32: Replace the legacy JIT with an IR-based one"
[#22565]: https://github.com/hrydgard/ppsspp/issues/22565 "Load game patches installed on a PSP, given its Fuse ID (Killzone: Liberation DLC)"
[#22568]: https://github.com/hrydgard/ppsspp/issues/22568 "Accurate VFPU dot products in every IR backend, on by default"
[#22571]: https://github.com/hrydgard/ppsspp/issues/22571 "VFPU: vrnds takes its seed from the vs field"
[#22574]: https://github.com/hrydgard/ppsspp/issues/22574 "Add's support for indexed textures, luma-only texture replacement"
[#22579]: https://github.com/hrydgard/ppsspp/issues/22579 "IR JIT: Multi-dot, compiling past branches, more Vec4 ops, and a sampling profiler"
[#22581]: https://github.com/hrydgard/ppsspp/issues/22581 "Resistance: Retribution: Fix the crash after the angel boss"
[#22585]: https://github.com/hrydgard/ppsspp/issues/22585 "Install Killzone: Liberation's DLC download without a PSP"
[#22586]: https://github.com/hrydgard/ppsspp/issues/22586 "RISC-V and LoongArch64 JITs: Accurate dot products, recent IR features, and fuzzer fixes"
[#22587]: https://github.com/hrydgard/ppsspp/issues/22587 "No-JIT speedups: IR interpreter block chaining, SIMD exact multi-dot, branchless skinning"
[#22590]: https://github.com/hrydgard/ppsspp/issues/22590 "Cheats: Support PSPAR (_M) codes"
[#22599]: https://github.com/hrydgard/ppsspp/issues/22599 "Move the \"hardware transform\" setting to developer tools, delete spline quality setting"
[#22602]: https://github.com/hrydgard/ppsspp/issues/22602 "GPU: Rasterize software depth on a worker thread"
[#22604]: https://github.com/hrydgard/ppsspp/issues/22604 "Debugger: Fix the Win32 VFPU window at high DPI, implement it in ImDebugger"
[#22605]: https://github.com/hrydgard/ppsspp/issues/22605 "libretro: Hand DarkStalkers' 384x224 source image to the frontend"
[#22608]: https://github.com/hrydgard/ppsspp/issues/22608 "SDL text: Reorder mixed-direction text with FriBidi"
[#22611]: https://github.com/hrydgard/ppsspp/issues/22611 "Mic: Implement sceAudioWaitInputEnd/PollInputEnd (follow-up to #22459)"
[#22614]: https://github.com/hrydgard/ppsspp/issues/22614 "Android 17: Local network permission, upload button, large-screen orientation"
[#22617]: https://github.com/hrydgard/ppsspp/issues/22617 "Fix the Medievil Dragon Armor fire at 60hz"
[#22618]: https://github.com/hrydgard/ppsspp/issues/22618 "GTA: Vice City Stories: Set the gas pedal on planes, so the hovercraft doesn't stick"
[#22153]: https://github.com/hrydgard/ppsspp/issues/22153 "Switch: build the libretro core from this tree"
[#22549]: https://github.com/hrydgard/ppsspp/issues/22549 "UDP(ENet) mode for adhocctl & aemu_postoffice relay"
[#22595]: https://github.com/hrydgard/ppsspp/issues/22595 "Add https support to FreeBSD builds (which also unbreaks builds where curl is installed and detected by find_package). Also, explicitly include <clocale> to unbreak with newer clang"
[#22603]: https://github.com/hrydgard/ppsspp/issues/22603 "Bejeweled 2: Work around race condition during loading, due to bad frame accounting"
[#22610]: https://github.com/hrydgard/ppsspp/issues/22610 "Compat flag for Amagoushi no Yakata 3D investigation hit-test readback (fixed PR)"
[#22616]: https://github.com/hrydgard/ppsspp/issues/22616 "Add built-in CSO packing functionality"
[#22619]: https://github.com/hrydgard/ppsspp/issues/22619 "GE: Make hardware and software transform depth agree more often, and keep more near/far-plane draws on the GPU"
[#22630]: https://github.com/hrydgard/ppsspp/issues/22630 "UI: Use Cmd for shortcuts on Mac and iOS, not Ctrl"
[#22634]: https://github.com/hrydgard/ppsspp/issues/22634 "sceVideocodec: Hand pictures back when the PSP's decoder does (fixes MGS Peace Walker cutscene end)"
[#22638]: https://github.com/hrydgard/ppsspp/issues/22638 "MSAA: Only multisample full size framebuffers"
[#22654]: https://github.com/hrydgard/ppsspp/issues/22654 "Fix Android crashes and ANRs from the 1.20.5-beta1 Play reports"
[#22659]: https://github.com/hrydgard/ppsspp/issues/22659 "Metal rendering backend"
[#22665]: https://github.com/hrydgard/ppsspp/issues/22665 "Firmware install: Faster through parallelism"
[#22667]: https://github.com/hrydgard/ppsspp/issues/22667 "Async savestates: compress and write on a worker thread"
[#22668]: https://github.com/hrydgard/ppsspp/issues/22668 "Savestate loads: keep JIT blocks and textures, pause menu waits for loads, review fixes"
[#22690]: https://github.com/hrydgard/ppsspp/issues/22690 "Media Engine part 1: Address space and core (off by default)"
[#22705]: https://github.com/hrydgard/ppsspp/issues/22705 "Media Engine part 6: The audio block, and what the POPS manager needs from the kernel"
[#22706]: https://github.com/hrydgard/ppsspp/issues/22706 "Tilt: Gyro-stabilized tilt on Android, right analog stick output"
[#22707]: https://github.com/hrydgard/ppsspp/issues/22707 "Boot PS1 EBOOTs through the firmware's POPS emulator"
[#22708]: https://github.com/hrydgard/ppsspp/issues/22708 "iOS: Feed the gyroscope into tilt input"
[#22710]: https://github.com/hrydgard/ppsspp/issues/22710 "POPS part 2: PS1 rendering fixes, driven by compat.ini"
[#22711]: https://github.com/hrydgard/ppsspp/issues/22711 "Activision Hits Remixed: Limit the front end to one frame per vblank"
[#22714]: https://github.com/hrydgard/ppsspp/issues/22714 "VSH: UMD discs and UMD Video in the XMB"
[#22715]: https://github.com/hrydgard/ppsspp/issues/22715 "VSH: Saved Data Utility, returning to the XMB, and network connection screen"
[#22717]: https://github.com/hrydgard/ppsspp/issues/22717 "Syphon Filter: Logan's Shadow: Fix the explosion smoke crashing at 60fps"
[#22718]: https://github.com/hrydgard/ppsspp/issues/22718 "Add overlay (bezel) support"
[#22728]: https://github.com/hrydgard/ppsspp/issues/22728 "Multi-swapchain (multi-window rendering) support, for Metal"
[#22731]: https://github.com/hrydgard/ppsspp/issues/22731 "Zuma: Correct aiming algorithm to behave better with analog sticks"
[#22733]: https://github.com/hrydgard/ppsspp/issues/22733 "AppImage: Also package PPSSPPHeadless, as an AppImage of its own"
[#22735]: https://github.com/hrydgard/ppsspp/issues/22735 "Multi-swapchain support for Vulkan (iOS TV mode, --game-window on Mac, Linux and Windows)"
[#22738]: https://github.com/hrydgard/ppsspp/issues/22738 "Android TV mode, and an 'External display' setting (iOS and Android)"
[#22740]: https://github.com/hrydgard/ppsspp/issues/22740 "Play UMD Video discs in the XMB from the game list, and fix video disc detection"
[#22747]: https://github.com/hrydgard/ppsspp/issues/22747 "POPS: Boot PS1 disc images (cue/bin, ccd/img, mds/mdf, CHD, iso) as converted EBOOTs made on the fly"
[#22749]: https://github.com/hrydgard/ppsspp/issues/22749 "PathBrowser: List the shares of a network server on Windows"
[#22751]: https://github.com/hrydgard/ppsspp/issues/22751 "UI: Introduce rounded rectangle primitive, round off the corners of settings and some main screen buttons"
[#22753]: https://github.com/hrydgard/ppsspp/issues/22753 "PathBrowser: Add a Network folder on Windows"
[#22754]: https://github.com/hrydgard/ppsspp/issues/22754 "Syphon Filter: Make cutscene timing frame rate independent (Dark Mirror, Logan's Shadow)"
[#22755]: https://github.com/hrydgard/ppsspp/issues/22755 "Another adhoc server ('SWAENET'), some logging reduction"
[#22760]: https://github.com/hrydgard/ppsspp/issues/22760 "Better layouts for large screens"
[#22761]: https://github.com/hrydgard/ppsspp/issues/22761 "Add Stereoscopic and Immersive VR to libretro core"
[#22766]: https://github.com/hrydgard/ppsspp/issues/22766 "Android: Use OpenSL ES for audio on TVs, add audio API and MMAP settings"
[#22768]: https://github.com/hrydgard/ppsspp/issues/22768 "XMB video: play MP4 and Motion JPEG from the memory stick"
[#22771]: https://github.com/hrydgard/ppsspp/issues/22771 "Settings: Build the settings screen from pages described as data"
[#22774]: https://github.com/hrydgard/ppsspp/issues/22774 "XMB: Show it in Recents, with an icon and its firmware version as the title"
[#22779]: https://github.com/hrydgard/ppsspp/issues/22779 "Setting reorg part #1: Break out Speed Hacks and PSP Settings into their own sub pages."
[#22782]: https://github.com/hrydgard/ppsspp/issues/22782 "Fixes for crashes and ANRs from the 1.21-beta1 Play reports"
[#22785]: https://github.com/hrydgard/ppsspp/issues/22785 "Build FFmpeg from a trimmed, vendored copy instead of prebuilt libraries"
[#22787]: https://github.com/hrydgard/ppsspp/issues/22787 "Ark vshctrl"
[#22789]: https://github.com/hrydgard/ppsspp/issues/22789 "Xmb home exit"
[#22792]: https://github.com/hrydgard/ppsspp/issues/22792 "Settings: General tab, pause screen save state refresh, UI polish"
[#22807]: https://github.com/hrydgard/ppsspp/issues/22807 "Firmware UI sounds"
[#22809]: https://github.com/hrydgard/ppsspp/issues/22809 "Fill in untranslated UI strings in 40 languages, fix wrong-language strings"
[#22810]: https://github.com/hrydgard/ppsspp/issues/22810 "Implement support for setting two common driver flags for Turnip (custom Adreno driver)"
[#22817]: https://github.com/hrydgard/ppsspp/issues/22817 "Fixes for crashes from the 1.20.5 beta Play reports: savedata list count, GL startup race"
[#22823]: https://github.com/hrydgard/ppsspp/issues/22823 "sceNetInet: errno per thread as on hardware, and the socket table"
[#22825]: https://github.com/hrydgard/ppsspp/issues/22825 "sceNetInet: Addresses in and out like the PSP"
[#22826]: https://github.com/hrydgard/ppsspp/issues/22826 "sceNetInet: Socket options as the PSP keeps them"
[#22827]: https://github.com/hrydgard/ppsspp/issues/22827 "sceNetInet: Poll and select as on hardware, and host sockets past FD_SETSIZE"
[#22828]: https://github.com/hrydgard/ppsspp/issues/22828 "sceNetInet: Recvmsg, Sendmsg rewritten, and sendto without an address"
[#22829]: https://github.com/hrydgard/ppsspp/issues/22829 "sceNetInet: TCP socket states and bind's port sharing"
[#22831]: https://github.com/hrydgard/ppsspp/issues/22831 "Built-in aemu_postoffice relay next to the built-in ad hoc server"
[#22835]: https://github.com/hrydgard/ppsspp/issues/22835 "Ad hoc 1/9: Socket fixes from the single-console tests"
[#22838]: https://github.com/hrydgard/ppsspp/issues/22838 "Lag sync: Fix drift and pacing. Set built-in relay to pump every millisecond"
[#22839]: https://github.com/hrydgard/ppsspp/issues/22839 "Play crash fixes: vertex range, interrupt and vtimer edge cases, GL push buffer"
[#22843]: https://github.com/hrydgard/ppsspp/issues/22843 "Ad hoc 2/9: sceNetAdhocDiscover states, GetPeerInfo on the local MAC"
[#22844]: https://github.com/hrydgard/ppsspp/issues/22844 "Ad hoc 3/9: sceNetAdhocMatching fixes from the pair tests"
[#22845]: https://github.com/hrydgard/ppsspp/issues/22845 "Ad hoc 4/9: Run the adhocctl client on the CPU thread, don't wait for the login"
[#22846]: https://github.com/hrydgard/ppsspp/issues/22846 "Ad hoc 5/9: Accurate PSP timing for adhocctl events"
[#22847]: https://github.com/hrydgard/ppsspp/issues/22847 "Ad hoc 6/9: Fail entering game mode the way a PSP does"
[#22848]: https://github.com/hrydgard/ppsspp/issues/22848 "Ad hoc 7/9: Leaving the network, and timing out a peer that left, as on a PSP"
[#22851]: https://github.com/hrydgard/ppsspp/issues/22851 "Ad hoc 9/9: Fixes from playing games, and 8x faster ad hoc tests"
[#22864]: https://github.com/hrydgard/ppsspp/issues/22864 "Ad hoc: Relay without fixed real-time waits"
[#22869]: https://github.com/hrydgard/ppsspp/issues/22869 "Android: Allow custom Vulkan drivers on Mali too"
[#22883]: https://github.com/hrydgard/ppsspp/issues/22883 "MIPSAnalyst: Add Koori no Bohyou (NPJH50186/ULJS00247) picking pass readback (Follow-up to #22514 and #22610)"
[#22889]: https://github.com/hrydgard/ppsspp/issues/22889 "Android: Minor input and audio latency improvements"
[#22891]: https://github.com/hrydgard/ppsspp/issues/22891 "Ad hoc: Fix NBA 2K13's joiner (scan list, relay self-connect, PtpFlush timing)"
[#22892]: https://github.com/hrydgard/ppsspp/issues/22892 "sceNetInet: Timed waits end late, and the other calls cost what they do on a PSP"
[#22894]: https://github.com/hrydgard/ppsspp/issues/22894 "Ad hoc: Fix Shaun White Snowboarding's game mode, send buffer occupancy, and FIXMEs settled on hardware"
[#22897]: https://github.com/hrydgard/ppsspp/issues/22897 "Ad hoc relay: Deliver back-to-back PTP sends about 1 ms apart"
[#22902]: https://github.com/hrydgard/ppsspp/issues/22902 "HLE: Fall back to our HLE when a game asks for a firmware module we haven't got"
[#22903]: https://github.com/hrydgard/ppsspp/issues/22903 "sceIo: Let pre-3.80 XMB music browsers read the memory stick"
[#22912]: https://github.com/hrydgard/ppsspp/issues/22912 "Vulkan: Work around a PowerVR crash when a vertex shader doesn't read the lights UBO"
[#22913]: https://github.com/hrydgard/ppsspp/issues/22913 "Warn when the installed firmware is for a different PSP model"
[#22919]: https://github.com/hrydgard/ppsspp/issues/22919 "Vulkan: Don't use cull distances on PowerVR"
[#22934]: https://github.com/hrydgard/ppsspp/issues/22934 "VR: OpenXR on Vulkan, with single-pass stereo (Quest)"
[#22936]: https://github.com/hrydgard/ppsspp/issues/22936 "GPU: Clip and cull on the CPU while keeping hardware transform, with CPU-lit clipped triangles"
[#22939]: https://github.com/hrydgard/ppsspp/issues/22939 "Harden file format parsers against malformed input"
[#22940]: https://github.com/hrydgard/ppsspp/issues/22940 "HLE: Range-check buffers and structs from game arguments"
[#22944]: https://github.com/hrydgard/ppsspp/issues/22944 "Ad hoc: Bound what the server and peers can make us store"
[#22945]: https://github.com/hrydgard/ppsspp/issues/22945 "Web server, HTTP client, inet: Check Origin and bound what the network can make us do"
[#22946]: https://github.com/hrydgard/ppsspp/issues/22946 "Lang files, 7z, sound effects: Bound what downloaded content can do"
[#22947]: https://github.com/hrydgard/ppsspp/issues/22947 "GE, texture packs, shaders: Bound memory access from GE commands and shared content"
[#22956]: https://github.com/hrydgard/ppsspp/issues/22956 "Game browser: Ctrl/Cmd+wheel and Ctrl/Cmd+Plus/Minus icon zoom; unify wheel units; drop SDL2 leftovers"
[#22961]: https://github.com/hrydgard/ppsspp/issues/22961 "sceNetApctl: Access point scans like a PSP's (MGS: Portable Ops and Peace Walker recruiting)"
[#22968]: https://github.com/hrydgard/ppsspp/issues/22968 "Game browser: Just grid and list, with an icon size each"
[#22974]: https://github.com/hrydgard/ppsspp/issues/22974 "KIRK: Make the ECDSA math about 700 times faster"
[#22975]: https://github.com/hrydgard/ppsspp/issues/22975 "bundle `PPSSPPHeadless` in the existing appimage"
[#22979]: https://github.com/hrydgard/ppsspp/issues/22979 "Compat: Report a small memory stick to MotoGP"
[#22980]: https://github.com/hrydgard/ppsspp/issues/22980 "iOS: Metal only (drop MoltenVK), and full debug symbols in archives"
[#22994]: https://github.com/hrydgard/ppsspp/issues/22994 "sceNetAdhocDiscover: Run the library's state machine; peers become visible when a PSP's would"
[#23012]: https://github.com/hrydgard/ppsspp/issues/23012 "Add a 'Limit framerate to 30 fps' setting, and a compat flag for it"
[#23015]: https://github.com/hrydgard/ppsspp/issues/23015 "Audio: Fix wrapping overflows, filter the SAS reverb's rate conversions"
[#23024]: https://github.com/hrydgard/ppsspp/issues/23024 "Audio: Make smooth audio use similar buffersizes to classic audio. Show stats."
[#23026]: https://github.com/hrydgard/ppsspp/issues/23026 "Rework 'Force real clock sync': Pace without spinning, shrink the audio buffer, call it Low-latency CPU timing"
[#23035]: https://github.com/hrydgard/ppsspp/issues/23035 "IR JIT: Compile ~38% faster, and measure compile stalls"
[#23036]: https://github.com/hrydgard/ppsspp/issues/23036 "Speed up module loading and unloading"
[#23040]: https://github.com/hrydgard/ppsspp/issues/23040 "Export saves as zip files, and share or save frame dumps"
[#23044]: https://github.com/hrydgard/ppsspp/issues/23044 "Report game crashes to the report server"
[#23045]: https://github.com/hrydgard/ppsspp/issues/23045 "libretro: support Vulkan stereo and immersive VR"
[#23047]: https://github.com/hrydgard/ppsspp/issues/23047 "Adreno 5xx: Work around framebuffer fetch (GL) and light ubershader (Vulkan) driver bugs"
[#23049]: https://github.com/hrydgard/ppsspp/issues/23049 "IR JITs: Compile blocks faster"
[#23053]: https://github.com/hrydgard/ppsspp/issues/23053 "JIT: Drop blocks whose code changed on a large icache invalidation"
[#23054]: https://github.com/hrydgard/ppsspp/issues/23054 "VR: Remove OpenGL VR, VR is Vulkan only"
[#23059]: https://github.com/hrydgard/ppsspp/issues/23059 "sceAac: Fix stream buffer overrun (Fortix crash), add LLE option"
[#23071]: https://github.com/hrydgard/ppsspp/issues/23071 "Fix missing question videos in Buzz! Quiz World"
[#23090]: https://github.com/hrydgard/ppsspp/issues/23090 "Camera: Make the XMB's Camera work, and fix capture restarts"
[#23102]: https://github.com/hrydgard/ppsspp/issues/23102 "SOCOM FTB3: Read back the scene luminance block when the game reads it"
[#23103]: https://github.com/hrydgard/ppsspp/issues/23103 "Gestures: Let the analog stick gesture drive either stick"
[#23104]: https://github.com/hrydgard/ppsspp/issues/23104 "Android: Let a home screen shortcut boot the XMB"
[#23105]: https://github.com/hrydgard/ppsspp/issues/23105 "Silent Hill: Origins: Fix framedump recording, and flashlight shadows and their flicker on hardware backends"
[#23111]: https://github.com/hrydgard/ppsspp/issues/23111 "Game list: Play the sound muxed into ICON1.PMF, in sync with its video"
[#23119]: https://github.com/hrydgard/ppsspp/issues/23119 "Split/Second: Read back the sun visibility buffer when the game counts it"
[#23126]: https://github.com/hrydgard/ppsspp/issues/23126 "UMD Video: Faster playback"
[#23135]: https://github.com/hrydgard/ppsspp/issues/23135 "SAS: Atrac3 voice streaming accuracy fixes"
[#23137]: https://github.com/hrydgard/ppsspp/issues/23137 "Silent Hill: Shattered Memories: Fix flashlight shadows and floor lines"
[#23139]: https://github.com/hrydgard/ppsspp/issues/23139 "Silent Hill: Origins flashlight fixes (D3D11 depth shift, TruncateBilinear)"
[#23145]: https://github.com/hrydgard/ppsspp/issues/23145 "SOCOM FTB3: Smooth the sky (CLUT8 depal ramp interpolation), enable depth raster"
[#23146]: https://github.com/hrydgard/ppsspp/issues/23146 "Vulkan: Write depth in the shader for discarding LESS draws on Adreno 6xx"
[#23149]: https://github.com/hrydgard/ppsspp/issues/23149 "Screen-linear colors for Spider-Man 3 (compat flag), and D3D11 depth rounding fix"
[#23150]: https://github.com/hrydgard/ppsspp/issues/23150 "OpenGL: Blit depth instead of drawing it on Adreno"
[#23152]: https://github.com/hrydgard/ppsspp/issues/23152 "Vulkan: On Mali, keep the depth when only the stencil is cleared at bind"
[#23156]: https://github.com/hrydgard/ppsspp/issues/23156 "Fix EQUAL depth redraws: Origins vertex snapping, Mali GL depth blit, PowerVR shader EQUAL"
[#23157]: https://github.com/hrydgard/ppsspp/issues/23157 "Log RetroAchievements Rich Presence and display it in Discord"
[#23160]: https://github.com/hrydgard/ppsspp/issues/23160 "Fix uneven 30fps when a game flips between halves of one buffer"
[#23161]: https://github.com/hrydgard/ppsspp/issues/23161 "Fix a Spider-Man 3 crash on Android, and make runs agree across hosts and sessions"
[#23046]: https://github.com/hrydgard/ppsspp/issues/23046 "LLE: Optionally run the firmware's sceUtility MsgDialog and OSK"
[#23163]: https://github.com/hrydgard/ppsspp/issues/23163 "ARM64: Faster exact VFPU dot products on in-order cores"
[#23165]: https://github.com/hrydgard/ppsspp/issues/23165 "ARM64: Faster exact VFPU dot products in the IR interpreter"
[#23167]: https://github.com/hrydgard/ppsspp/issues/23167 "Audio: Fix a buzz from latching a refilled buffer's start too early"
[#23168]: https://github.com/hrydgard/ppsspp/issues/23168 "VSH: Fix browsing and launching ARK-5 disc images"
[#23169]: https://github.com/hrydgard/ppsspp/issues/23169 "VSH: Avoid false equalizer popups on game list transitions"
[#23174]: https://github.com/hrydgard/ppsspp/issues/23174 "Replace the 'PPSSPP' sound theme with some new, less annoying sounds."
[#23177]: https://github.com/hrydgard/ppsspp/issues/23177 "Kenka Banchou Bros: Read back the bloom source before the CPU bright pass"
[#23187]: https://github.com/hrydgard/ppsspp/issues/23187 "Adhoc: No data from a peer before it's in the peer list (Kurohyou 2 room joins)"
[#23189]: https://github.com/hrydgard/ppsspp/issues/23189 "NHL 07: Fix the long wait and the slow fade before infrastructure mode, and an Android crash"
[#23192]: https://github.com/hrydgard/ppsspp/issues/23192 "IR: Keep vmmul, vtfm4, vcmp and vcrsp as vectors around the exact dot products"
[#23194]: https://github.com/hrydgard/ppsspp/issues/23194 "x86-64 IR JIT: Vector vcmp, multi-dots and the cross product, like ARM64"
[#23195]: https://github.com/hrydgard/ppsspp/issues/23195 "Lumines: Keep the VS lobby waiting for ESTABLISHED after accepting a challenge"
[#23196]: https://github.com/hrydgard/ppsspp/issues/23196 "IR: Optimize the backends without multi-dots moves in vmmul and with 1-lane prefixes"
[#23198]: https://github.com/hrydgard/ppsspp/issues/23198 "SDL: allow building the EGL context without X11"
[#23206]: https://github.com/hrydgard/ppsspp/issues/23206 "Adhoc: Hold back PDP data from a peer not yet listed instead of dropping it"
[#23220]: https://github.com/hrydgard/ppsspp/issues/23220 "Compat: Centered lines for MX vs ATV Reflex"
[#23226]: https://github.com/hrydgard/ppsspp/issues/23226 "UMD Video: Fix pause on progressive discs, faster colour conversion and uploads"
[#23234]: https://github.com/hrydgard/ppsspp/issues/23234 "Loader: Support multi-partition ISOs"
[#23247]: https://github.com/hrydgard/ppsspp/issues/23247 "Lag sync: Start the clock when the boot is done"
[#23253]: https://github.com/hrydgard/ppsspp/issues/23253 "Granular mixer: Fix overruns and underruns without lag sync, at boot and when the cap drops"
[#23259]: https://github.com/hrydgard/ppsspp/issues/23259 "FramebufferManager: Read back Silent Hill: Origins' save icon block transfer"
[#23260]: https://github.com/hrydgard/ppsspp/issues/23260 "VR: Fix stereo, make the pointer less prone to scrolling, add VR settings to the pause screen"
[#23262]: https://github.com/hrydgard/ppsspp/issues/23262 "libretro: Nintendo Switch 2 (libounce) build"
[#23264]: https://github.com/hrydgard/ppsspp/issues/23264 "Switch: Bring back the standalone SDL3 build as an .nro, with a CI job"
[#23268]: https://github.com/hrydgard/ppsspp/issues/23268 "Switch: Build against p-sam's SDL3 port now that it has our touch and audio fixes"
[#23279]: https://github.com/hrydgard/ppsspp/issues/23279 "Syphon Filter: Fix the LS ladder landing and the DM catwalk cutscene at 60fps"
[#23280]: https://github.com/hrydgard/ppsspp/issues/23280 "Vulkan: Turn off per-sample shading with MSAA on Adreno 7xx, 8xx and X"
[#23314]: https://github.com/hrydgard/ppsspp/issues/23314 "Android: Don't show the game on a second display on AYN devices, add 'Play on this screen'"
[#23316]: https://github.com/hrydgard/ppsspp/issues/23316 "Don't boot PSP firmware updaters; show the installed firmware and Launch XMB on the install screen"
[#23321]: https://github.com/hrydgard/ppsspp/issues/23321 "iOS/macOS: Info.plist updates, and download iCloud games in the background before booting them"
[#23330]: https://github.com/hrydgard/ppsspp/issues/23330 "TexCache: Don't dump, replace or scale the PPGe font atlas at its fake address"
[#23332]: https://github.com/hrydgard/ppsspp/issues/23332 "Update adhoc-servers.json to include my server"
[#23335]: https://github.com/hrydgard/ppsspp/issues/23335 "RetroAchievements: Fixes from a review (hardcore debugger bypass, PBP hashing, retired clients)"
[#23337]: https://github.com/hrydgard/ppsspp/issues/23337 "Metal: GPU family checks for A8/A8X, fix texture and encoder leaks and other review findings"
[#23338]: https://github.com/hrydgard/ppsspp/issues/23338 "UI: Keep focus in slider popups during live updates, and don't close them with Enter"
[#23339]: https://github.com/hrydgard/ppsspp/issues/23339 "Fix x64 UWP JIT crash on game start, plus minor fixes"
[#23341]: https://github.com/hrydgard/ppsspp/issues/23341 "XMB: Allow firmware 1.00 and fix the version warning; Pause screen: Add Take screenshot"
[#23344]: https://github.com/hrydgard/ppsspp/issues/23344 "Horizon: Retry the memory base when the kernel refuses a view"
[#23346]: https://github.com/hrydgard/ppsspp/issues/23346 "sceNetInet: Support socket type 10, which keeps each send's data apart"
[#23347]: https://github.com/hrydgard/ppsspp/issues/23347 "Adhoc: Balance HLE call stack for internal sceNetAdhocPdpSend/Recv"
[#23348]: https://github.com/hrydgard/ppsspp/issues/23348 "Adhoc: Fix P2P matching cancel/timeout ping-pong loop"
[#23350]: https://github.com/hrydgard/ppsspp/issues/23350 "iOS: Fix overlays: Save picked overlay images as PNG, and create the target folder first"
[#23361]: https://github.com/hrydgard/ppsspp/issues/23361 "Silent Hill: Shattered Memories: Fix the unlit left part of the screen during door animations, and stop recreating a 1024x64 framebuffer"
[#23366]: https://github.com/hrydgard/ppsspp/issues/23366 "Metal: Fix the startup crash on A8/A8X (iPad Air 2), caused by texture swizzles"
[#23367]: https://github.com/hrydgard/ppsspp/issues/23367 "sceMpeg: Fix double free in PMP playback from calling ~H264Frames() on a live object"
[#23368]: https://github.com/hrydgard/ppsspp/issues/23368 "Fix three crashes and ANRs from the first v2.0 Play reports"
[#23370]: https://github.com/hrydgard/ppsspp/issues/23370 "Windows: Stay in fullscreen when the window is minimized and restored"
[#23371]: https://github.com/hrydgard/ppsspp/issues/23371 "UI atlas: Build the atlas without buttons.svg, and stop retrying a failed atlas every frame"
[#23372]: https://github.com/hrydgard/ppsspp/issues/23372 "VR: Fix swapped stereo eyes in games that flip only Z, add a swap-eyes setting"
[#23373]: https://github.com/hrydgard/ppsspp/issues/23373 "Vulkan: Turn off MSAA sample shading on Adreno 6xx too"
[#23380]: https://github.com/hrydgard/ppsspp/issues/23380 "GPU: Fix video texture clamping for frames copied row by row and frames smaller than 480x272"
[#23382]: https://github.com/hrydgard/ppsspp/issues/23382 "UI: Edit the slider popups' value in the system input dialog on Android"
[#23384]: https://github.com/hrydgard/ppsspp/issues/23384 "Fix two 2.0 slowdowns on phones: inline depth raster on Android/iOS, no fragment depth clamp for skinned draws"
[#23391]: https://github.com/hrydgard/ppsspp/issues/23391 "Depal: Don't treat a CLUT with a big jump as a smooth ramp"
[#23393]: https://github.com/hrydgard/ppsspp/issues/23393 "Vulkan: Recognize Mali-G1-Ultra for hardware texture scaling"
[#23394]: https://github.com/hrydgard/ppsspp/issues/23394 "Memstick setup: Create the PSP folders when choosing app private data"
[#23395]: https://github.com/hrydgard/ppsspp/issues/23395 "Don't convert a framebuffer back after it was only read in another format"
[#23396]: https://github.com/hrydgard/ppsspp/issues/23396 "Launch PS1 EBOOTs from the XMB, and fix converted ones hanging with firmware 3.95 to 5.05"
[#23399]: https://github.com/hrydgard/ppsspp/issues/23399 "Self-texturing: Fix MotorStorm copying the whole render target 31 times a frame"
[#23400]: https://github.com/hrydgard/ppsspp/issues/23400 "Depal: Convert framebuffers in a separate pass for filtered draws, in Vulkan and OpenGL"
[#23403]: https://github.com/hrydgard/ppsspp/issues/23403 "OpenGL: Fix vertex shader compile errors and flat shading on GL 3.0-3.2 (Panfrost)"
[#23406]: https://github.com/hrydgard/ppsspp/issues/23406 "OpenGL: Fix S3TC textures in GLES builds, a framebuffer creation hang, and CLUT lookups on GL 3.0-3.2"
[#23408]: https://github.com/hrydgard/ppsspp/issues/23408 "sceFont: Use the HLE by default again, and the real libfont only for listed games"
[#23409]: https://github.com/hrydgard/ppsspp/issues/23409 "Compat: Report a small memory stick to the SBK Superbike games"
[#23413]: https://github.com/hrydgard/ppsspp/issues/23413 "GPU: Skip the fragment shader depth clamp for flat draws at the depth limits"
[#23416]: https://github.com/hrydgard/ppsspp/issues/23416 "sceSas: Mix on the emulation thread by default"
[#23417]: https://github.com/hrydgard/ppsspp/issues/23417 "Vulkan: Create shader modules and pipelines one at a time on PowerVR"
[#23419]: https://github.com/hrydgard/ppsspp/issues/23419 "Silent Hill: Shattered Memories: Fix the flashlight lighting up the wall behind trees, and delete TolerantDepthEqual"
[#23423]: https://github.com/hrydgard/ppsspp/issues/23423 "Vulkan: Skip the PowerVR EQUAL depth test workaround for depth from the same pass"
[#23429]: https://github.com/hrydgard/ppsspp/issues/23429 "macOS: Modern app icons, with dark, tinted and clear variants on macOS 26"
[#23433]: https://github.com/hrydgard/ppsspp/issues/23433 "Adhoc: Fix game mode waking a thread from an unrelated wait when it ends"
[#23434]: https://github.com/hrydgard/ppsspp/issues/23434 "sceFont: Fix font selection, Korean glyphs and shadows, tested on a PSP"
[#23435]: https://github.com/hrydgard/ppsspp/issues/23435 "Adhoc: Lock the speed while scanning or joining a group, not only once you are in one"
[#23436]: https://github.com/hrydgard/ppsspp/issues/23436 "Graphics: Add 3D projection hacks (field of view scale and aspect ratio) on all backends, remove VRForce"
[#23438]: https://github.com/hrydgard/ppsspp/issues/23438 "Fix crashes and ANRs from Play reports on v2.0 (ME event after LoadExec, 32-bit Vulkan mapping, loader checks, Android UI thread)"
[#23440]: https://github.com/hrydgard/ppsspp/issues/23440 "sceAudio: Wait for a SAS mix on the SAS thread before mixing the channels"
[#23441]: https://github.com/hrydgard/ppsspp/issues/23441 "Move Fast memory to the developer settings, and fix ignoring bad accesses in the JITs (incl. ARM32)"
[#23442]: https://github.com/hrydgard/ppsspp/issues/23442 "OpenCFile: Accept mode 'ab' with the libretro VFS, so shader caches are kept"
[#23445]: https://github.com/hrydgard/ppsspp/issues/23445 "sceSas: Make the reverb resampling filters integer, and fix the output filter's alignment"
[#23446]: https://github.com/hrydgard/ppsspp/issues/23446 "sceUtility: Reserve as much memory for the real mpeg.prx as for our HLE"
[#23448]: https://github.com/hrydgard/ppsspp/issues/23448 "Misc fixes: FOV slider unit, SoftGPU curve culling, popup centering on resize"
[#23449]: https://github.com/hrydgard/ppsspp/issues/23449 "Curves: Software-clip a patch only without clip distances, and only at the near plane"
[#23450]: https://github.com/hrydgard/ppsspp/issues/23450 "UWP: Always handle the system Back request, so B on Xbox doesn't exit the app"
[#23455]: https://github.com/hrydgard/ppsspp/issues/23455 "Metal: Respect Apple2/Apple3 limits, and cap the render scale by the max texture size"
[#23456]: https://github.com/hrydgard/ppsspp/issues/23456 "Android: Open, start and close the audio streams on a thread of their own"
[#23457]: https://github.com/hrydgard/ppsspp/issues/23457 "Fix crashes from the v2.0 Play reports: misaligned bounding box reads, JIT out of memory, popups outliving their screen, and more"
[#23459]: https://github.com/hrydgard/ppsspp/issues/23459 "Fix ANRs from a stuck render or worker thread: break loops, swapchain acquire, thread pool teardown"
[#23461]: https://github.com/hrydgard/ppsspp/issues/23461 "VSH: List the disc images in the current games folder in the XMB's game list"
[#23463]: https://github.com/hrydgard/ppsspp/issues/23463 "DrawPixels: Don't reuse a cached texture made from the same bytes in another format"
[#23464]: https://github.com/hrydgard/ppsspp/issues/23464 "OpenGL: Copy color between framebuffers with glCopyTexSubImage2D"
[#23465]: https://github.com/hrydgard/ppsspp/issues/23465 "OpenGL: Blit depth before the current pass when it hasn't used depth yet"
[#23466]: https://github.com/hrydgard/ppsspp/issues/23466 "Line expansion: Offset UVs by one texel again, not the whole texture"
[#23379]: https://github.com/hrydgard/ppsspp/issues/23379 "Vulkan: Stop interpolating texture coordinates and colors at the centroid"
[#23468]: https://github.com/hrydgard/ppsspp/issues/23468 "Fix Play crashes: status bar ANR, spline buffer overrun, no render pass after screenshots with Skip buffer effects"
[#23469]: https://github.com/hrydgard/ppsspp/issues/23469 "Translate the JIT out-of-memory error, update aemu_postoffice, add the 6.3-inch iPhone screenshot size"
[#23475]: https://github.com/hrydgard/ppsspp/issues/23475 "Fix memory safety bugs in file format parsers, and guard firmware auto-install"
[#23477]: https://github.com/hrydgard/ppsspp/issues/23477 "Graphics: Add '3D camera hacks', bringing back the VR camera offsets on all backends"
[#23478]: https://github.com/hrydgard/ppsspp/issues/23478 "Adhoc: Lock the speed for a pending join only while the server is there"
[#23479]: https://github.com/hrydgard/ppsspp/issues/23479 "sceMpeg: Don't count the PMP packet's padding as data"
[#23480]: https://github.com/hrydgard/ppsspp/issues/23480 "UI: Make context menus scroll, and place them 12px below their button"
[#23486]: https://github.com/hrydgard/ppsspp/issues/23486 "Gran Turismo: Turn off the half-pixel camera jitter meant for the PSP's LCD"
[#23490]: https://github.com/hrydgard/ppsspp/issues/23490 "x64 IR JIT: Make compiled blocks writable, then executable, on W^X platforms (UWP)"
[#23491]: https://github.com/hrydgard/ppsspp/issues/23491 "Crash fixes from the v2.0 Play reports"
[#23493]: https://github.com/hrydgard/ppsspp/issues/23493 "3D camera hacks: Relax culling when the view is changed, and update the sliders live"
[#23494]: https://github.com/hrydgard/ppsspp/issues/23494 "GPU: Clip flat shaded draws at the near plane on the CPU, keeping hardware transform (Cars Race-O-Rama white dust on Mali)"
[#23509]: https://github.com/hrydgard/ppsspp/issues/23509 "HLE: Keep the return value of the syscall after a frame limit hook's vblank wait"
[#23510]: https://github.com/hrydgard/ppsspp/issues/23510 "Jeanne d'Arc: Hook the frame limiter so it runs at an even 30fps, or 60 with the 30fps limit off"
[#23511]: https://github.com/hrydgard/ppsspp/issues/23511 "Compat: Limit Fate/Unlimited Codes, Bleach 7 and Kamen Rider SCH to 30fps"
[#23512]: https://github.com/hrydgard/ppsspp/issues/23512 "Android: Fix system bars and window sizing issues (re-hide bars before Android 11, split screen, hardware scaling)"
[#23513]: https://github.com/hrydgard/ppsspp/issues/23513 "Fix crashes from Play reports: null atlas images, external display, large sound files, exit"
[#23514]: https://github.com/hrydgard/ppsspp/issues/23514 "Compat: Limit Burnout Dominator to 30fps, and Crazy Taxi only in ad hoc (new LimitFrameRateTo30InAdhoc)"
[#23515]: https://github.com/hrydgard/ppsspp/issues/23515 "OpenXR - Remove obsolete ForceMono"
[#23524]: https://github.com/hrydgard/ppsspp/issues/23524 "Android: Move theme bar color changes, SD card lookup, mic stream and sensor setup off the UI thread"
[#23525]: https://github.com/hrydgard/ppsspp/issues/23525 "Fix crashes: CRC thread creation failure, bounding box test with large indexed draws"
[#23527]: https://github.com/hrydgard/ppsspp/issues/23527 "Gamedata install: Don't fail old savestates over counts the dialog never used"
[#23528]: https://github.com/hrydgard/ppsspp/issues/23528 "SaveState: Only say a state is from a newer version when it is"
[#23529]: https://github.com/hrydgard/ppsspp/issues/23529 "SaveState: Stop failing loads over values real versions save"
[#23530]: https://github.com/hrydgard/ppsspp/issues/23530 "Misc fixes: game start intro, Remote ISO on SD card, Android haptics, GE debugger stepping"
[#23532]: https://github.com/hrydgard/ppsspp/issues/23532 "Cheats: Add an info button that shows what a cheat does"
[#23533]: https://github.com/hrydgard/ppsspp/issues/23533 "Compat: Limit Bleach: Heat the Soul 1 to 6 to 30fps in ad hoc"
[#23540]: https://github.com/hrydgard/ppsspp/issues/23540 "Adhoc: Get the server list from the report server, with server status and uptime"
[#23541]: https://github.com/hrydgard/ppsspp/issues/23541 "Firmware: Add an option to launch the XMB at startup, and --xmb as an alias for --vsh"
[#23543]: https://github.com/hrydgard/ppsspp/issues/23543 "Fix crashes and ANRs: thread name use-after-free, small root thread stack, GL framebuffer status, companion ELF reads, sensor events and orientation on the UI thread"
[#23545]: https://github.com/hrydgard/ppsspp/issues/23545 "SaveState: Load older states with pending HLE calls, clamp more old values"
[#23548]: https://github.com/hrydgard/ppsspp/issues/23548 "Texture filtering: Don't force nearest on framebuffers"
[#23551]: https://github.com/hrydgard/ppsspp/issues/23551 "iOS: Hide the screen rotation setting on iPad"
[#23553]: https://github.com/hrydgard/ppsspp/issues/23553 "Flat stereo: Separate the eyes like VR, add a separation setting, and move the settings to their own page"
[#23555]: https://github.com/hrydgard/ppsspp/issues/23555 "GPU: Allow textures and CLUTs in the scratchpad"
[#23556]: https://github.com/hrydgard/ppsspp/issues/23556 "Compat: Disallow framebuffers at an offset in all WWE SmackDown vs RAW games"
[#23560]: https://github.com/hrydgard/ppsspp/issues/23560 "GLES: Turn off range culling on Mali with OpenGL ES 2.0"
[#23561]: https://github.com/hrydgard/ppsspp/issues/23561 "Android: Fix crashes and ANRs from the v2.0.1 Play reports"
[#23562]: https://github.com/hrydgard/ppsspp/issues/23562 "Metal: Check the Mac GPU families in feature detection, instead of assuming every Mac GPU has everything"
[#23563]: https://github.com/hrydgard/ppsspp/issues/23563 "Metal: Add stereo rendering, with layered rendering"
[#23566]: https://github.com/hrydgard/ppsspp/issues/23566 "Compat: Recopy self-textured reads in Silent Hill: Shattered Memories"
[#23568]: https://github.com/hrydgard/ppsspp/issues/23568 "Fix the black window of the non-VR build on Meta Quest"
[#23571]: https://github.com/hrydgard/ppsspp/issues/23571 "OpenGL: Don't use GL_ARB_shader_bit_encoding on Intel desktop GL below 3.3"
[#23576]: https://github.com/hrydgard/ppsspp/issues/23576 "Net: Warn about MAC addresses with the group bit set, seed the MAC generator properly"
[#23577]: https://github.com/hrydgard/ppsspp/issues/23577 "Fix the sharp bilinear shader on older Mali GPUs, the savedata name check and callbacks during non-CB waits; remove stale reports"
[#23578]: https://github.com/hrydgard/ppsspp/issues/23578 "Fix crashes in the memory view, immediate vertices, SpriteBorderFix and CoreTiming"
[#23583]: https://github.com/hrydgard/ppsspp/issues/23583 "Vulkan: Work around stencil writes from discarded fragments on PowerVR Rogue"
[#23587]: https://github.com/hrydgard/ppsspp/issues/23587 "libretro: forward emulated vibration to the frontend's rumble interface"
[#23588]: https://github.com/hrydgard/ppsspp/issues/23588 "HLE: Keep the HLE sceMpeg and sceMp4 when the installed firmware is older than the game needs"
