
#include "PretendoWindow.h"


// -----------------------------------------------------------------------------
// InvalidateWindowContents
//
// Invalidates the first child view of a debugger/tool window.  Tool windows own
// their drawing views, and BWindow itself does not provide Invalidate().
//
// Parameters:
//   window - Tool/debugger window whose main child view should be redrawn.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
static void
InvalidateWindowContents (BWindow *window)
{
	if (!window) {
		return;
	}

	if (!window->Lock()) {
		return;
	}

	BView *child = window->ChildAt(0);

	if (child) {
		child->Invalidate();
	}

	window->Unlock();
}


// -----------------------------------------------------------------------------
// ResetCPUDisasmWindow
//
// Resets and invalidates the CPU disassembly view if the disassembly window is
// currently open.  This is used on ROM load/reset because InvalidateDebugViews()
// intentionally skips the disassembler during single-step refreshes.
//
// Parameters:
//   window - CPU disassembly tool window.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
static void
ResetCPUDisasmWindow (BWindow *window)
{
	if (!window) {
		return;
	}

	if (!window->Lock()) {
		return;
	}

	BView *child = window->ChildAt(0);
	CPUDisasmView *view = dynamic_cast<CPUDisasmView *>(child);

	if (view) {
		view->ResetView();
	} else if (child) {
		child->Invalidate();
	}

	window->Unlock();
}


// -----------------------------------------------------------------------------
// InvalidateViewTree
//
// Invalidates a view and all of its child views.  This is useful after display
// mode changes where app_server backing-store contents may be stale.
//
// Parameters:
//   view - Root view to invalidate.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
static void
InvalidateViewTree (BView *view)
{
	if (!view) {
		return;
	}

	view->Invalidate(view->Bounds());

	for (int32 i = 0; ; i++) {
		BView *child = view->ChildAt(i);

		if (!child) {
			break;
		}

		InvalidateViewTree(child);
	}
}


static void
ResetAPUFrameSequencerWindow (BWindow *window)
{
	if (!window) {
		return;
	}

	if (!window->Lock()) {
		return;
	}

	BView *child = window->ChildAt(0);

	APUFrameSequencerView *view = dynamic_cast<APUFrameSequencerView *>(child);

	if (view) {
		view->ResetView();
	}

	window->Unlock();
}


// -----------------------------------------------------------------------------
// PretendoWindow::PretendoWindow
//
// Creates the main emulator window, initializes menus, video buffers, audio
// streaming, settings, palette state, and the emulator worker thread.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
PretendoWindow::PretendoWindow()
	: BWindow (BRect (0, 0, screen_size::WIDTH-1, screen_size::HEIGHT-1),
				"Pretendo", B_TITLED_WINDOW, B_NOT_RESIZABLE, 0)
{
	// ui things
	AddMenu();
	BRect bounds(Bounds());
	bounds.OffsetTo(B_ORIGIN);
	bounds.top = fMenuHeight;
	fView = new PretendoView(bounds, this);
	AddChild(fView);
	fView->MakeFocus();
	SetFeel(B_NORMAL_WINDOW_FEEL);

	// setup video buffers
	void *bitsArea;
	void *dirtyArea;

	fBitsArea = create_area("pretendo_frame_buffer", &bitsArea, B_ANY_ADDRESS,
							((screen_size::WIDTH * 2) * (screen_size::HEIGHT * 2) * 4 +
							B_PAGE_SIZE-1) & ((uint32)-1 ^ (B_PAGE_SIZE-1)), B_NO_LOCK,
							B_READ_AREA | B_WRITE_AREA);

	fDirtyArea = create_area("pretendo_dirty_buffer", &dirtyArea, B_ANY_ADDRESS,
							 ((screen_size::WIDTH * 2) * (screen_size::HEIGHT * 2) * 4 +
							 B_PAGE_SIZE-1) & ((uint32)-1 ^ (B_PAGE_SIZE-1)), B_NO_LOCK,
							 B_READ_AREA | B_WRITE_AREA);

	if (fBitsArea < B_OK || fDirtyArea < B_OK) {
		(new BAlert("Error", "Can't allocate video buffers.  Quitting.",
			"Sorry", nullptr, nullptr, B_WIDTH_AS_USUAL, B_STOP_ALERT))->Go();
		be_app->PostMessage(B_QUIT_REQUESTED);
	} else {
		memset(bitsArea, 0x0, (screen_size::WIDTH*2) * (screen_size::HEIGHT*2) * 4);
		memset(dirtyArea, 0xff, (screen_size::WIDTH*2) * (screen_size::HEIGHT*2) * 4);

		fBackBuffer.bits = reinterpret_cast<uint8 *>(bitsArea);
		fDirtyBuffer.bits = reinterpret_cast<uint8 *>(dirtyArea);
	}

	fBitmap = new BBitmap(BRect(0, 0, screen_size::WIDTH - 1, screen_size::HEIGHT - 1),
						  B_RGB32, false, true);

	if (! fBitmap || ! fBitmap->IsValid()) {
		(new BAlert("Error", "Can't create video bitmap.  Quitting.","Sorry",
					nullptr, nullptr, B_WIDTH_AS_USUAL, B_STOP_ALERT))->Go();
		be_app->PostMessage(B_QUIT_REQUESTED);
	} else {
		fBitmapBits = reinterpret_cast<uint8 *>(fBitmap->Bits());
		ClearBitmap(false);
	}

	// setup a BBitmap for overlay framework (checks for overlay support inherently)
	// this will always fail until we get hardware accelerated video
	bool overlayOK = false;

	bounds.Set(0, 0, screen_size::WIDTH-1, screen_size::HEIGHT-1);
	fOverlayBitmap = new BBitmap(bounds, B_BITMAP_WILL_OVERLAY, B_YCbCr422);
	overlayOK = fOverlayBitmap && fOverlayBitmap->IsValid();

	if (overlayOK) {
		fVideoMenu->ItemAt(2)->SetEnabled(true);
		fOverlayBits = reinterpret_cast<uint8 *>(fOverlayBitmap->Bits());
		ClearBitmap(true);
	} else {
		if (fOverlayBitmap) {
			delete fOverlayBitmap;
			fOverlayBitmap = nullptr;
		}

		fView->SetViewColor(0, 0, 0);
		ClearBitmap(false);
		fVideoMenu->ItemAt(2)->SetEnabled(false);
	}

	// start video
	fFullScreen =
	fFrameworkChanging = false;
	fFramework =
	fPrevFramework = video_framework::NONE;
	fDoubled = false;
	fClear = 0;

	if (overlayOK) {
		ChangeFramework(video_framework::OVERLAY);
	} else {
		ChangeFramework(video_framework::BITMAP);
	}

	/*
	 * Initialize fullscreen menu availability using the
	 * current stopped emulator state.
	 */
	UpdateFullscreenMenuAvailability();

	// sound
	// we don't need to upscale the buffer size if using the MediaKit, so divide it out
	fAudioStream = new AudioStream(nes::apu::kOutputFrequency, 8, 1, nes::apu::kBufferSize / 4);

	// ---------------------------------------------------------------------
	// Initialize the frontend debugger-stop policy before creating the
	// emulator worker thread.
	//
	// No execution-related debugger windows are open at startup.
	// Configured debugger stops become active when one of those windows
	// is opened through the frontend.
	// ---------------------------------------------------------------------

	nes::cpu::debug_set_breaks_enabled(false);

	// this is the emulator processing loop
	// thread gets a cheeky name, as per Be Book
	char const *threadNames[] = {
		"pocket calculator",
		"keystroke logger",
		"bitcoin miner",
		"password finder",
		"nsa surveillance thread",
		"aes encryption cracker",
		"network traffic monitor",
		"prime finder",
		"mersenne twister",
		"fibonacci sequence generator",
		"numbers station"
	};

	int32 const index = (rand() % 11);
	fThread = spawn_thread(emulator_thread, threadNames[index], B_DISPLAY_PRIORITY,
						   reinterpret_cast<void *>(this));
	if (fThread < B_OK) {
		// we couldn't spawn the main thread, party over.  everyone go home
		(new BAlert("Error", "Couldn't spawn main thread.  Quitting.", "Sorry",
		 nullptr, nullptr, B_WIDTH_AS_USUAL, B_STOP_ALERT))->Go();

		be_app->PostMessage(B_QUIT_REQUESTED);
	} else {
		fRunning = false;
	}

	// we need a mutual exclusion to protect threaded code
	if (fThread >= B_OK) {
		fMutex = new Mutex("pretendo_mutex");
		fMutex->Lock();
		resume_thread(fThread);
	}

	fSettingsMessage = new BMessage;
	LoadSettings();

	// do any post-settings setup

	// Initialize the emulator palette through the PaletteWindow constructor.
	// The temporary window applies the palette and is then closed.
	fPaletteWindow = new PaletteWindow(this, false);

	// dispose of this since we don't need it anymore
	if (fPaletteWindow->Lock()) {
		fPaletteWindow->Quit();
		fPaletteWindow = nullptr;
	}

	// move MenuBarIcon according to window size
	int32 const scale = static_cast<int32>(fDoubled) + 1;
	int32 const x = screen_size::WIDTH * scale - MenuBarIcon::WIDTH - MenuBarIcon::PADDING;
	int32 const y = MenuBarIcon::PADDING;

	fMenuBarIcon->MoveTo(x, y);
}


// -----------------------------------------------------------------------------
// PretendoWindow::~PretendoWindow
//
// Stops and releases emulator resources, closes owned child windows, saves
// settings, and releases allocated video/audio objects.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
PretendoWindow::~PretendoWindow()
{
	// break everything down and clean up
	fRunning = false;
	fThread = B_BAD_THREAD_ID;


	// -------------------------------------------------------------------------
	// Audio
	// -------------------------------------------------------------------------

	if (fAudioStream) {
		fAudioStream->Stop();
		delete fAudioStream;
		fAudioStream = nullptr;
	}


	// -------------------------------------------------------------------------
	// Video resources
	// -------------------------------------------------------------------------

	if (fBitmap) {
		delete fBitmap;
		fBitmap = nullptr;
	}

	if (fOverlayBitmap) {
		delete fOverlayBitmap;
		fOverlayBitmap = nullptr;
	}

	if (fBitsArea >= 0) {
		delete_area(fBitsArea);
	}

	if (fDirtyArea >= 0) {
		delete_area(fDirtyArea);
	}


	// -------------------------------------------------------------------------
	// Tool/debug windows
	//
	// BWindows are not deleted directly.  They must be locked and Quit().
	// -------------------------------------------------------------------------


	// CPU tools

	if (fCPUStatusWindow != nullptr) {
		if (fCPUStatusWindow->Lock()) {
			fCPUStatusWindow->Quit();
		}
	}

	if (fCPUDisasmWindow != nullptr) {
		if (fCPUDisasmWindow->Lock()) {
			fCPUDisasmWindow->Quit();
		}
	}

	if (fCPUMemoryWindow != nullptr) {
		if (fCPUMemoryWindow->Lock()) {
			fCPUMemoryWindow->Quit();
		}
	}

	if (fCPUTraceWindow != nullptr) {
		if (fCPUTraceWindow->Lock()) {
			fCPUTraceWindow->Quit();
		}
	}

	if (fZeroPageWindow != nullptr) {
		if (fZeroPageWindow->Lock()) {
			fZeroPageWindow->Quit();
		}
	}

	if (fStackWindow != nullptr) {
		if (fStackWindow->Lock()) {
			fStackWindow->Quit();
		}
	}

	if (fBreakPointWindow != nullptr) {
		if (fBreakPointWindow->Lock()) {
			fBreakPointWindow->Quit();
		}
	}


	// APU tools

	if (fAPUStatusWindow != nullptr) {
		if (fAPUStatusWindow->Lock()) {
			fAPUStatusWindow->Quit();
		}
	}

	if (fAPUWriteLogWindow != nullptr) {
		if (fAPUWriteLogWindow->Lock()) {
			fAPUWriteLogWindow->Quit();
		}
	}

	if (fAPUExplorerWindow != nullptr) {
		if (fAPUExplorerWindow->Lock()) {
			fAPUExplorerWindow->Quit();
		}
	}

	if (fAPUScopeWindow != nullptr) {
		if (fAPUScopeWindow->Lock()) {
			fAPUScopeWindow->Quit();
		}
	}

	if (fAPUFrameSequencerWindow != nullptr) {
		if (fAPUFrameSequencerWindow->Lock()) {
			fAPUFrameSequencerWindow->Quit();
		}
	}


	// PPU tools

	if (fPPUStatusWindow != nullptr) {
		if (fPPUStatusWindow->Lock()) {
			fPPUStatusWindow->Quit();
		}
	}

	if (fPPUWriteLogWindow != nullptr) {
		if (fPPUWriteLogWindow->Lock()) {
			fPPUWriteLogWindow->Quit();
		}
	}

	if (fPPUMemoryWindow != nullptr) {
		if (fPPUMemoryWindow->Lock()) {
			fPPUMemoryWindow->Quit();
		}
	}


	// Graphics/debugger tools

	if (fPaletteDebugWindow != nullptr) {
		if (fPaletteDebugWindow->Lock()) {
			fPaletteDebugWindow->Quit();
		}
	}

	if (fOAMDebugWindow != nullptr) {
		if (fOAMDebugWindow->Lock()) {
			fOAMDebugWindow->Quit();
		}
	}


	// Pattern Table tools

	if (fPatternTable1Window != nullptr) {
		if (fPatternTable1Window->Lock()) {
			fPatternTable1Window->Quit();
		}
	}

	if (fPatternTable2Window != nullptr) {
		if (fPatternTable2Window->Lock()) {
			fPatternTable2Window->Quit();
		}
	}


	// Name Table tools

	if (fNameTable1Window != nullptr) {
		if (fNameTable1Window->Lock()) {
			fNameTable1Window->Quit();
		}
	}

	if (fNameTable2Window != nullptr) {
		if (fNameTable2Window->Lock()) {
			fNameTable2Window->Quit();
		}
	}

	if (fNameTable3Window != nullptr) {
		if (fNameTable3Window->Lock()) {
			fNameTable3Window->Quit();
		}
	}

	if (fNameTable4Window != nullptr) {
		if (fNameTable4Window->Lock()) {
			fNameTable4Window->Quit();
		}
	}

	// Other tools

	if (fMapperExplorerWindow != nullptr) {
		if (fMapperExplorerWindow->Lock()) {
			fMapperExplorerWindow->Quit();
		}
	}


	// General tools

	if (fROMInfoWindow != nullptr) {
		if (fROMInfoWindow->Lock()) {
			fROMInfoWindow->Quit();
		}
	}

	if (fPaletteWindow != nullptr) {
		if (fPaletteWindow->Lock()) {
			fPaletteWindow->Quit();
		}
	}

	if (fInputWindow != nullptr) {
		if (fInputWindow->Lock()) {
			fInputWindow->Quit();
		}
	}


	// -------------------------------------------------------------------------
	// Remaining main-window resources
	// -------------------------------------------------------------------------

	if (fMutex) {
		fMutex->Unlock();
	}

	SaveSettings();

	delete fSettingsMessage;
	fSettingsMessage = nullptr;

	delete fOpenPanel;
	fOpenPanel = nullptr;

	delete fROMDirectoryPanel;
	fROMDirectoryPanel = nullptr;

	Hide();
	Sync();
}


// -----------------------------------------------------------------------------
// PretendoWindow::MessageReceived
//
// Dispatches application messages from menus, file refs, video rendering,
// emulator controls, settings dialogs, and debugger/tool-window commands.
//
// Parameters:
//   message - Message received by the main window.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::MessageReceived (BMessage *message)
{
	switch (message->what) {
		case messages::DRAW_BITMAP:
			if (fView && fBitmap) {
				fView->SetDisplayBitmap(fBitmap);
				fView->CaptureLastFrame(fBitmap);

				// Keep the existing live-video path working.
				fView->DrawBitmap(fBitmap, fView->Bounds());
			}
			break;

		case messages::CHANGE_RENDER:
		{
			/*
			 * Retrieve the requested rendering framework from
			 * the marked video menu item.
			 */
			BMenuItem *requestedItem = fVideoMenu->FindMarked();

			if (requestedItem) {
				const int32 requestedIndex = fVideoMenu->IndexOf(requestedItem);

				if (requestedIndex >= 0) {
					ChangeFramework(static_cast<video_framework>(requestedIndex));
				}
			}

			/*
			 * ChangeFramework() may reject the requested transition.
			 *
			 * Restore the menu selection from the actual framework
			 * so a rejected request cannot leave an incorrect menu
			 * item marked.
			 */
			BMenuItem *frameworkItem = fVideoMenu->ItemAt(fFramework);

			if (frameworkItem) {
				frameworkItem->SetMarked(true);
			}
		}
		break;

		case messages::LEAVE_FULLSCREEN:
			ChangeFramework(fPrevFramework);
			break;

		case messages::FULLSCREEN_READY:
		{
			void *screen = nullptr;

		   /*
			* Identify the VideoScreen that generated this notification.
			*/
			if (message->FindPointer("screen", &screen) != B_OK) {
				break;
			}

			/*
			 * Ignore stale notifications from an earlier fullscreen
			 * instance or a transition that is no longer pending.
			 */
			if (screen != fVideoScreen || fFramework != video_framework::FULLSCREEN || !fFrameworkChanging) {
				break;
			}

			/*
			 * Validate the framebuffer before handing it to the renderer.
			 *
			 * The existing fullscreen MMX blitter requires an 8-bit
			 * framebuffer and one byte per source pixel.
			 */
			if (fVideoScreen->Bits() == nullptr || fVideoScreen->RowBytes() <= 0 ||
				fVideoScreen->BytesPerPixel() != 1) {

				/*
				 * Convert the invalid-ready notification into the normal
				 * fullscreen failure path.
				 */
				BMessage failed(messages::FULLSCREEN_FAILED);
				failed.AddPointer("screen", fVideoScreen);
				PostMessage(&failed);
				break;
			}

			/*
			 * Ensure the emulator thread cannot render while the
			 * framebuffer configuration is being changed.
			 */
			if (!LockMutex(500000)) {
				BMessage failed(messages::FULLSCREEN_FAILED);
				failed.AddPointer("screen", fVideoScreen);
				PostMessage(&failed);
				break;
			}

			/*
			 * Configure the fullscreen framebuffer.
			 *
			 * The display is 640x480 B_CMAP8, while the MMX blitter
			 * produces a centered 512x480 image from the 256x240
			 * NES back buffer.
			 */
			SetFrontBuffer(fVideoScreen->Bits(), B_CMAP8, fVideoScreen->BytesPerPixel(), fVideoScreen->RowBytes());
			fFullScreen = true;

			ClearControllerInput();

			/*
			 * All framebuffer state is initialized. The emulator may
			 * now present completed frames through DrawFullScreen().
			 */
			fFrameworkChanging = false;

			UnlockMutex();
		}
		break;


		// -----------------------------------------------------------------------------
		// FULLSCREEN_FAILED message handler
		//
		// Handles a failure to initialize the fullscreen display.
		//
		// Rejects notifications from obsolete VideoScreen instances, clears the
		// pending framework transition, and restores windowed bitmap rendering.
		//
		// This handler is intended for failures during initial fullscreen setup,
		// not normal fullscreen disconnection.
		//
		// Parameters:
		//   message - Incoming fullscreen failure notification.
		//
		// Returns:
		//   Nothing.
		// -----------------------------------------------------------------------------
		case messages::FULLSCREEN_FAILED:
		{
			void *screen = nullptr;

			/*
			 * Retrieve the VideoScreen instance that reported the failure.
			 */
			if (message->FindPointer("screen", &screen) != B_OK) {
				break;
			}

			/*
			 * Ignore stale notifications or failures received when no
			 * fullscreen connection is pending.
			 */
			if (screen != fVideoScreen || fFramework != video_framework::FULLSCREEN ||!fFrameworkChanging) {
				break;
			}

			/*
			 * Cancel the pending fullscreen transition.
			 *
			 * ChangeFramework() rejects overlapping transitions, so this
			 * flag must be cleared before attempting recovery.
			 */
			fFrameworkChanging = false;

			/*
			 * Restore the normal windowed bitmap renderer.
			 *
			 * ChangeFramework() handles tearing down VideoScreen,
			 * restoring the bitmap front buffer, and updating the
			 * video framework state.
			 */
			ChangeFramework(video_framework::BITMAP);
		}
		break;

		case messages::ROM_LOADED:
			OnLoadROM(message);
			break;

		case messages::SHOW_OPEN:
			if (fOpenPanel == nullptr) {
				fOpenPanel = new ROMFilePanel();
				fOpenPanel->SetPanelDirectory(fROMDirectory);
			}

			fOpenPanel->Show();
			break;

		case B_REFS_RECEIVED:
		{
			entry_ref ref;

			if (message->FindRef("refs", &ref) == B_OK) {
				BPath path(&ref);

				if (path.InitCheck() == B_OK) {
					LoadROMPath(path.Path());
				}
			}

		} break;

		case messages::FREE_ROM:
			OnFreeROM();
			break;

		case messages::ROM_INFO:
			OnROMInfo();
			break;

		case messages::SHOW_ABOUT:
			be_app->PostMessage(B_ABOUT_REQUESTED);
			break;

		case messages::QUIT:
			OnQuit();
			break;

		case messages::CPU_RUN:
			OnRun();
			break;

		case messages::CPU_STOP:
			OnStop();
			break;

		case messages::CPU_PAUSE:
			OnPause();
			break;

		case messages::RST_SOFT:
			OnSoftReset();
			break;

		case messages::RST_HARD:
			OnHardReset();
			break;

		case messages::DEBUG_STEP_INSTRUCTION:
			DebugStepInstruction();
			break;

		case messages::DEBUG_STEP_FRAME:
			DebugStepFrame();
			break;

		case messages::DEBUG_RESUME:
			DebugResumeExecution();
			break;

		case messages::DEBUG_UPDATE_ACTIVATION:
			UpdateDebuggerActivation();
			break;

		case messages::DEBUG_REQUEST_CPU_TRACE:
			HandleCPUTraceSnapshotRequest(message);
			break;

		case messages::CFG_INPUT:
			OnConfigureInput();
			break;

		case messages::SET_ROMDIR:
			OnSetRomDirectory();
			break;

		case messages::ADJ_PALETTE:
			OnAdjustPalette();
			break;

		case messages::VIEW_PTNTBL1:
			OnViewPatternTable1();
			break;

		case messages::VIEW_PTNTBL2:
			OnViewPatternTable2();
			break;

		case messages::VIEW_NTBL1:
			OnViewNameTable1();
			break;

		case messages::VIEW_NTBL2:
			OnViewNameTable2();
			break;

		case messages::VIEW_NTBL3:
			OnViewNameTable3();
			break;

		case messages::VIEW_NTBL4:
			OnViewNameTable4();
			break;

		case messages::ENABLE_SQ1:
			OnAudioSquare1();
			break;

		case messages::ENABLE_SQ2:
			OnAudioSquare2();
			break;

		case messages::ENABLE_TRI:
			OnAudioTriangle();
			break;

		case messages::ENABLE_NOISE:
			OnAudioNoise();
			break;

		case messages::ENABLE_DMC:
			OnAudioDMC();
			break;

		case messages::ENABLE_EXP:
			OnExpansionAudio(message);
			break;

		case messages::RECV_ROM_DIR:
			OnReceiveRomDirectory(message);
			break;

		case messages::VIEW_PALDBG:
			OnViewPaletteDebugger();
			break;

		case messages::VIEW_OAMDBG:
			OnViewOAMDebugger();
			break;

		case messages::VIEW_PPUSTAT:
			OnViewPPUStatusWindow();
			break;

		case messages::VIEW_PPULOG:
			OnViewPPUWriteLogWindow();
			break;

		case messages::VIEW_PPUMEM:
			OnViewPPUMemoryWindow();
			break;

		case messages::VIEW_CPUSTAT:
			OnViewCPUStatusWindow();
			break;

		case messages::VIEW_CPUDISASM:
			OnViewCPUDisasmWindow();
			break;

		case messages::VIEW_CPUMEM:
			OnViewCPUMemoryWindow();
			break;

		case messages::VIEW_CPUTRACE:
			OnViewCPUTraceWindow();
			break;

		case messages::VIEW_ZERO_PAGE:
			OnViewZeroPageWindow();
			break;

		case messages::VIEW_STACK:
			OnViewStackWindow();
			break;

		case messages::VIEW_BREAKPOINTS:
			OnViewBreakPointWindow();
			break;

		case messages::VIEW_APUSTATUS:
			OnViewAPUStatusWindow();
			break;

		case messages::VIEW_APULOG:
			OnViewAPUWriteLogWindow();
			break;

		case messages::VIEW_APUEXPLORER:
			OnViewAPUExplorerWindow();
			break;

		case messages::VIEW_APUSCOPE:
			OnViewAPUScopeWindow();
			break;

		case messages::VIEW_APU_FRAMESEQ:
			OnViewAPUFrameSequencerWindow();
			break;

		case messages::VIEW_MAPPER_EXPLORER:
			OnViewMapperExplorerWindow();
			break;

		default:
			break;
	}

	BWindow::MessageReceived(message);
}


// -----------------------------------------------------------------------------
// PretendoWindow::WindowActivated
//
// Handles main-window activation changes.  The current implementation delegates
// to BWindow and leaves emulator/tool focus state unchanged.
//
// Parameters:
//   flag - true when the window becomes active.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::WindowActivated (bool flag)
{
	BWindow::WindowActivated(flag);
}


// -----------------------------------------------------------------------------
// PretendoWindow::UpdateFullscreenMenuAvailability
//
// Synchronizes fullscreen menu availability with the current emulator
// execution state and video framework transition state.
//
// Fullscreen entry is permitted only while an emulator session is active
// and execution is neither normally paused nor debugger-suspended.
//
// The fullscreen menu item remains available when fullscreen is already
// active, provided no framework transition is in progress.
//
// This function must execute on the main window looper. Automatic
// debugger suspension is reflected when MenusBeginning() refreshes
// the menu state.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::UpdateFullscreenMenuAvailability()
{
	if (!fVideoMenu) {
		return;
	}

	BMenuItem *fullscreenItem =
			fVideoMenu->ItemAt(video_framework::FULLSCREEN);

	if (!fullscreenItem) {
		return;
	}

	const bool fullscreenEnabled =
			fRunning
			&& !fFrameworkChanging
			&& (fFramework == video_framework::FULLSCREEN
					|| !IsEmulatorPaused());

	fullscreenItem->SetEnabled(fullscreenEnabled);
}


// -----------------------------------------------------------------------------
// PretendoWindow::MenusBeginning
//
// Updates execution-dependent menu availability and synchronizes the video
// framework menu with the currently selected rendering framework.
//
// Refreshing fullscreen availability here also accounts for automatic
// BreakPoint and memory watchpoint suspension without requiring the
// emulator worker thread to modify menu items.
//
// Builds the temporary recent-ROM submenu before the menu bar is displayed.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::MenusBeginning()
{
	UpdateExpansionAudioMenu();
	UpdateFullscreenMenuAvailability();

	/*
	 * The selected rendering framework is authoritative,
	 * rather than the menu item's previously marked state.
	 */
	if (fVideoMenu) {
		BMenuItem *frameworkItem = fVideoMenu->ItemAt(fFramework);

		if (frameworkItem) {
			frameworkItem->SetMarked(true);
		}
	}

	// set up recently opened ROM menu, we keep 5 most recent
	// item list count seems to be off by 1
	int32 const recentItems = 5+1;

	BMenu *menu = BRecentFilesList::NewFileListMenu("Load ROM" B_UTF8_ELLIPSIS,
			nullptr, nullptr, this->PreferredHandler(),
			recentItems, false, nullptr, 0,
			"application/x-vnd.scantysnax-Pretendo");

	fFileMenu->AddItem(new BMenuItem(menu, new BMessage(messages::SHOW_OPEN)), 0);

	BWindow::MenusBeginning();
}


// -----------------------------------------------------------------------------
// PretendoWindow::MenusEnded
//
// Removes the temporary recent-ROM submenu after menu tracking ends.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::MenusEnded()
{
	// remove the recent files list
	fFileMenu->RemoveItem(static_cast<int32>(0)); // keep this 32-bit friendly

	BWindow::MenusEnded();
}


// -----------------------------------------------------------------------------
// PretendoWindow::QuitRequested
//
// Requests application shutdown, releases the emulator mutex to stop the worker
// thread, waits for the thread to exit, and posts B_QUIT_REQUESTED to the app.
//
// Parameters:
//   None.
//
// Returns:
//   true to allow the window to close.
// -----------------------------------------------------------------------------
bool
PretendoWindow::QuitRequested()
{
	// Destroy the emulator mutex and wait for the worker thread to exit.
	//
	// The shutdown sequence is sensitive to ordering. Preserve this
	// sequence unless the emulator thread lifecycle is redesigned.
	status_t ret;

	delete fMutex;
	fMutex = nullptr;

	wait_for_thread(fThread, &ret);

	fRunning = false;
	be_app->PostMessage(B_QUIT_REQUESTED);

	return true;
}


// -----------------------------------------------------------------------------
// PretendoWindow::ResizeTo
//
// Resizes the emulator window while accounting for the menu bar height.
//
// Parameters:
//   width  - Requested client width.
//   height - Requested emulator-view height, excluding the menu bar.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::ResizeTo (float width, float height)
{
	height += fMenuHeight; // account for menubar height

	BWindow::ResizeTo (width, height);
}



// -----------------------------------------------------------------------------
// PretendoWindow::Zoom
//
// Toggles between native 1x and MMX-scaled 2x windowed video.
//
// The display bitmap is recreated at the selected resolution so Haiku's
// app_server no longer needs to enlarge a smaller NES bitmap.
//
// The menu-bar icon is repositioned to match the new window width.
//
// Parameters:
//   origin - Requested zoom origin, unused.
//   width  - Requested zoom width, unused.
//   height - Requested zoom height, unused.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::Zoom (BPoint origin, float width, float height)
{
	(void)origin;
	(void)width;
	(void)height;

	/*
	 * Do not change the windowed video configuration while a
	 * fullscreen transition is in progress.
	 */
	if (fFrameworkChanging || fFramework == video_framework::FULLSCREEN) {
		return;
	}

	const bool doubled = !fDoubled;

	/*
	 * Configure the bitmap before resizing the window.
	 *
	 * If allocation fails, retain the existing scale and bitmap.
	 */
	if (!ConfigureWindowedBitmap(doubled)) {
		return;
	}

	const int32 scale = fDoubled ? 2 : 1;
	const int32 newWidth = screen_size::WIDTH * scale;
	const int32 newHeight = screen_size::HEIGHT * scale;

	ResizeTo(newWidth, newHeight);

	/*
	 * Move the menu-bar icon to the right edge of the resized window.
	 */
	fMenuBarIcon->MoveTo(newWidth - MenuBarIcon::icon_size::WIDTH -
						 MenuBarIcon::icon_size::PADDING, MenuBarIcon::icon_size::PADDING);

	fMenuHeight = fMenuBar->Bounds().IntegerHeight();

	/*
	 * Repaint the resized view. The next completed video frame
	 * will perform a complete bitmap update.
	 */
	if (fView != nullptr) {
		fView->Invalidate(fView->Bounds());
	}
}



// -----------------------------------------------------------------------------
// PretendoWindow::AddMenu
//
// Builds the main menu bar, emulator controls, video/audio settings menus, and
// debugger/tool menus.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::AddMenu()
{
	fMenuBar = new BMenuBar(BRect(0, 0, screen_size::WIDTH, screen_size::MENU_HEIGHT), "pretendo_menu");
	AddChild(fMenuBar);
	fFileMenu = new BMenu("File");
	fMenuBar->AddItem(fFileMenu);

	fEmuMenu = new BMenu("Emulator");
	fMenuBar->AddItem(fEmuMenu);

	fSettingsMenu = new BMenu("Settings");
	fMenuBar->AddItem(fSettingsMenu);

	fToolMenu = new BMenu("Tools");
	fMenuBar->AddItem(fToolMenu);

	// for "Load ROM..." see MenusBeginning and MenusEnded
	fFileMenu->AddItem(new BMenuItem("Free ROM", new BMessage(messages::FREE_ROM)));
	fFileMenu->AddItem(new BMenuItem("ROM Info" B_UTF8_ELLIPSIS, new BMessage(messages::ROM_INFO)));
	fFileMenu->AddSeparatorItem();
	fFileMenu->AddItem (new BMenuItem("About" B_UTF8_ELLIPSIS, new BMessage(messages::SHOW_ABOUT)));
	fFileMenu->AddSeparatorItem();
	fFileMenu->AddItem(new BMenuItem("Quit", new BMessage(messages::QUIT)));

	fEmuMenu->AddItem(new BMenuItem("Run", new BMessage(messages::CPU_RUN)));
	fEmuMenu->AddItem(new BMenuItem("Pause", new BMessage(messages::CPU_PAUSE)));
	fEmuMenu->AddItem(new BMenuItem("Stop", new BMessage(messages::CPU_STOP)));
	fEmuMenu->AddSeparatorItem();
	fEmuMenu->AddItem(new BMenuItem("Reset (soft)", new BMessage(messages::RST_SOFT)));
	fEmuMenu->AddItem(new BMenuItem("Reset (hard)", new BMessage(messages::RST_HARD)));

	fVideoMenu = new BMenu("Video");
	fSettingsMenu->AddItem(fVideoMenu);
	fVideoMenu->AddItem(new BMenuItem("None", new BMessage (messages::CHANGE_RENDER)));
	fVideoMenu->AddItem(new BMenuItem("Bitmap", new BMessage(messages::CHANGE_RENDER)));
	fVideoMenu->AddItem(new BMenuItem("Overlay", new BMessage(messages::CHANGE_RENDER)));
	fVideoMenu->AddItem(new BMenuItem("WindowScreen", new BMessage(messages::CHANGE_RENDER), 'F'));
	fVideoMenu->SetRadioMode(true);

	fAudioMenu = new BMenu("Audio");
	fSettingsMenu->AddItem(fAudioMenu);
	fAudioMenu->AddItem(new BMenuItem("Square 1", new BMessage(messages::ENABLE_SQ1)));
	fAudioMenu->AddItem(new BMenuItem("Square 2", new BMessage(messages::ENABLE_SQ2)));
	fAudioMenu->AddItem(new BMenuItem("Triangle", new BMessage(messages::ENABLE_TRI)));
	fAudioMenu->AddItem(new BMenuItem("Noise", new BMessage(messages::ENABLE_NOISE)));
	fAudioMenu->AddItem(new BMenuItem("DMC/DPCM", new BMessage(messages::ENABLE_DMC)));

	// eli: move these to settings
	(fAudioMenu->ItemAt(nes::apu::sound_channel::SQUARE1))->SetMarked(true);
	(fAudioMenu->ItemAt(nes::apu::sound_channel::SQUARE2))->SetMarked(true);
	(fAudioMenu->ItemAt(nes::apu::sound_channel::TRIANGLE))->SetMarked(true);
	(fAudioMenu->ItemAt(nes::apu::sound_channel::NOISE))->SetMarked(true);
	(fAudioMenu->ItemAt(nes::apu::sound_channel::DPCM))->SetMarked(true);
	fAudioMenu->AddSeparatorItem();

	fExpansionAudioMenu = new BMenu("Expansion Audio");
	fAudioMenu->AddItem(fExpansionAudioMenu);
	fExpansionAudioMenu->SetEnabled(false);

	fSettingsMenu->AddItem(new BMenuItem("Adjust Palette" B_UTF8_ELLIPSIS, new BMessage(messages::ADJ_PALETTE)));
	fSettingsMenu->AddItem(new BMenuItem("Setup Input" B_UTF8_ELLIPSIS, new BMessage(messages::CFG_INPUT)));
	fSettingsMenu->AddItem(new BMenuItem("Set ROM Directory" B_UTF8_ELLIPSIS, new BMessage(messages::SET_ROMDIR)));

	fCPUToolMenu = new BMenu("CPU");
	fToolMenu->AddItem(fCPUToolMenu);
	fCPUToolMenu->AddItem(new BMenuItem("View Status" B_UTF8_ELLIPSIS, new BMessage(messages::VIEW_CPUSTAT)));
	fCPUToolMenu->AddItem(new BMenuItem("View Disassembly" B_UTF8_ELLIPSIS, new BMessage(messages::VIEW_CPUDISASM)));
	fCPUToolMenu->AddItem(new BMenuItem("View Memory" B_UTF8_ELLIPSIS, new BMessage(messages::VIEW_CPUMEM)));
	fCPUToolMenu->AddItem(new BMenuItem("View CPU Trace" B_UTF8_ELLIPSIS, new BMessage(messages::VIEW_CPUTRACE)));
	fCPUToolMenu->AddItem(new BMenuItem("View Zero Page" B_UTF8_ELLIPSIS, new BMessage(messages::VIEW_ZERO_PAGE)));
	fCPUToolMenu->AddItem(new BMenuItem("View Stack" B_UTF8_ELLIPSIS, new BMessage(messages::VIEW_STACK)));
	fCPUToolMenu->AddItem(new BMenuItem("View Breakpoints" B_UTF8_ELLIPSIS, new BMessage(messages::VIEW_BREAKPOINTS)));

	fPPUToolMenu = new BMenu("PPU");
	fToolMenu->AddItem(fPPUToolMenu);
	fPPUToolMenu->AddItem(new BMenuItem("View Status" B_UTF8_ELLIPSIS, new BMessage(messages::VIEW_PPUSTAT)));
	fPPUToolMenu->AddItem(new BMenuItem("View Write Log" B_UTF8_ELLIPSIS, new BMessage(messages::VIEW_PPULOG)));
	fPPUToolMenu->AddItem(new BMenuItem("View Memory" B_UTF8_ELLIPSIS, new BMessage(messages::VIEW_PPUMEM)));
	fPPUToolMenu->AddItem(new BMenuItem("View Palettes" B_UTF8_ELLIPSIS, new BMessage(messages::VIEW_PALDBG)));
	fPPUToolMenu->AddItem(new BMenuItem("View OAM" B_UTF8_ELLIPSIS, new BMessage(messages::VIEW_OAMDBG)));
	fPPUToolMenu->AddSeparatorItem();

	fPatternTableMenu = new BMenu("View Pattern Tables");
	fPatternTableMenu->AddItem(new BMenuItem("1 ($0000)", new BMessage(messages::VIEW_PTNTBL1)));
	fPatternTableMenu->AddItem(new BMenuItem("2 ($1000)", new BMessage(messages::VIEW_PTNTBL2)));
	fPPUToolMenu->AddItem(fPatternTableMenu);

	fNameTableMenu = new BMenu("View Name Tables");
	fNameTableMenu->AddItem(new BMenuItem("1 ($2000)", new BMessage(messages::VIEW_NTBL1)));
	fNameTableMenu->AddItem(new BMenuItem("2 ($2400)", new BMessage(messages::VIEW_NTBL2)));
	fNameTableMenu->AddItem(new BMenuItem("3 ($2800)", new BMessage(messages::VIEW_NTBL3)));
	fNameTableMenu->AddItem(new BMenuItem("4 ($2C00)", new BMessage(messages::VIEW_NTBL4)));
	fPPUToolMenu->AddItem(fNameTableMenu);

	fAPUToolMenu = new BMenu("APU");
	fToolMenu->AddItem(fAPUToolMenu);
	fAPUToolMenu->AddItem(new BMenuItem("View Status" B_UTF8_ELLIPSIS, new BMessage(messages::VIEW_APUSTATUS)));
	fAPUToolMenu->AddItem(new BMenuItem("View Write Log" B_UTF8_ELLIPSIS, new BMessage(messages::VIEW_APULOG)));
	fAPUToolMenu->AddItem(new BMenuItem("View Explorer" B_UTF8_ELLIPSIS, new BMessage(messages::VIEW_APUEXPLORER)));
	fAPUToolMenu->AddItem(new BMenuItem("View Oscilloscope" B_UTF8_ELLIPSIS, new BMessage(messages::VIEW_APUSCOPE)));
	fAPUToolMenu->AddItem(new BMenuItem("View Frame Sequencer" B_UTF8_ELLIPSIS, new BMessage(messages::VIEW_APU_FRAMESEQ)));
	fToolMenu->AddSeparatorItem();
	fToolMenu->AddItem(new BMenuItem("Mapper Explorer" B_UTF8_ELLIPSIS, new BMessage(messages::VIEW_MAPPER_EXPLORER)));

	// menu icon
	fMenuBarIcon = new MenuBarIcon(fMenuBar);
	fMenuBar->AddChild(fMenuBarIcon);
	fMenuHeight = fMenuBar->Bounds().Height();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnLoadROM
//
// Loads a ROM from a message containing a "rom_path" string.  The actual ROM
// load/reset/debug refresh work is centralized in LoadROMPath() so manual file
// loading, recent-document loading, and other future load paths behave the same.
//
// Parameters:
//   message - Message containing the "rom_path" string.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnLoadROM (BMessage *message)
{
	BString path;

	if (message->FindString("rom_path", &path) != B_OK) {
		return;
	}

	LoadROMPath(path.String());
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnFreeROM
//
// Stops emulation, clears debugger/input/audio state, unloads the current ROM,
// clears the cached video frame, and refreshes debugger windows so no stale ROM
// state remains visible.
//
// CPU memory inspection state is cleared after cartridge unload so hovered
// and locked addresses, together with automatic instruction following, do not
// carry over into a subsequently loaded ROM. The memory viewer's base
// address and window layout are preserved.
//
// Both CPU execution histories are discarded. The CPU Trace view also
// discards its live and frozen snapshots, selection, scroll position, and
// outstanding snapshot requests before returning to live follow-newest mode.
//
// The CPU execution trace is cleared while emulation is stopped and the
// emulator mutex remains retained.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnFreeROM()
{
        if (fAudioStream) {
			fAudioStream->SetMuted(true);
        }

        OnStop();

        ClearControllerInput();

        nes::apu::debug_set_audio_muted(false);
        nes::ppu::system_paused = false;

        if (fAudioStream) {
			fAudioStream->ClearBuffer();
			fAudioStream->SetMuted(false);
        }

        nes::cart.unload();

        /*
         * Clear ROM-specific CPU memory inspection state while
         * preserving the current memory-view position.
         */
        if (fCPUMemoryWindow != nullptr) {
			if (fCPUMemoryWindow->Lock()) {
				CPUMemoryView *view = fCPUMemoryWindow->View();

				if (view) {
					view->Clear();
				}

				fCPUMemoryWindow->Unlock();
			}
        }

        /*
         * The cartridge is now gone, so remove any mapper-dependent
         * expansion-audio tabs from the APU debugger windows.
         */
        if (fAPUExplorerWindow != nullptr) {
			if (fAPUExplorerWindow->Lock()) {
				fAPUExplorerWindow->UpdateExpansionTab();
				fAPUExplorerWindow->Unlock();
			}
        }

        if (fAPUStatusWindow != nullptr) {
			if (fAPUStatusWindow->Lock()) {
				fAPUStatusWindow->UpdateExpansionTab();
				fAPUStatusWindow->Unlock();
			}
        }

        if (fAPUScopeWindow != nullptr) {
			if (fAPUScopeWindow->Lock()) {
				fAPUScopeWindow->UpdateExpansionTab();
				fAPUScopeWindow->Unlock();
			}
        }

        ClearVideoView();

        /*
         * Discard both forms of CPU execution history belonging
         * to the previously loaded cartridge.
         */
        nes::cpu::debug_clear_instruction_trace();
        nes::cpu::debug_clear_trace();

        /*
         * Discard ROM-specific CPU Trace viewer state, including
         * cached live entries, frozen snapshots, selected entries,
         * and outstanding asynchronous snapshot requests.
         */
        if (fCPUTraceWindow != nullptr) {
			if (fCPUTraceWindow->Lock()) {
				CPUTraceView *view = fCPUTraceWindow->View();

				if (view) {
					view->Clear();
				}

				fCPUTraceWindow->Unlock();
			}
        }

        InvalidateDebugViews();
        ResetCPUDisasmWindow(fCPUDisasmWindow);
}


// -----------------------------------------------------------------------------
// PretendoWindow::ForceFullRedraw
//
// Forces the main emulator window and its child views to repaint after a displaygit diff --check
// mode transition, such as leaving fullscreen.  The function clears the root
// view background, clears the emulator view, invalidates the view hierarchy, and
// then asks the window to process pending updates.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::ForceFullRedraw()
{
	if (!Lock()) {
		return;
	}

	BView *root = ChildAt(0);

	if (root) {
		root->SetHighColor(216, 216, 216);
		root->FillRect(root->Bounds());
		InvalidateViewTree(root);
	}

	if (fView) {
		fView->SetHighColor(0, 0, 0);
		fView->FillRect(fView->Bounds());
		fView->Invalidate(fView->Bounds());
	}

	UpdateIfNeeded();

	Unlock();

	RedrawLastFrame();
}


// -----------------------------------------------------------------------------
// PretendoWindow::ForceFullBitmapRedraw
//
// Forces the next DrawBitmap() call to copy the entire emulator back buffer into
// the windowed front bitmap instead of relying on the dirty buffer.  This is
// useful after returning from fullscreen, where stale windowed pixels may not be
// represented in the dirty buffer.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::ForceFullBitmapRedraw()
{
	fForceFullBitmapRedraw = true;
}



// -----------------------------------------------------------------------------
// PretendoWindow::ConfigureWindowedBitmap
//
// Creates a windowed RGB32 bitmap at the requested NES display scale.
//
// The 1x bitmap is 256x240 and the 2x bitmap is 512x480. The NES back
// buffer remains at its native resolution; scaling is performed later
// by the windowed RGB32 blitter.
//
// Bitmap replacement is synchronized with the emulator thread. When
// emulation is paused or stopped, the existing pause/stop mechanism
// already holds the emulator mutex.
//
// Parameters:
//   doubled - true for 2x rendering, false for native 1x rendering.
//
// Returns:
//   true if the bitmap is configured successfully.
// -----------------------------------------------------------------------------

bool
PretendoWindow::ConfigureWindowedBitmap (bool doubled)
{
	const int32 scale = doubled ? 2 : 1;
	const int32 width = screen_size::WIDTH * scale;
	const int32 height = screen_size::HEIGHT * scale;

	// Avoid recreating a bitmap with the correct size and format.
	if (fBitmap != nullptr && fBitmap->IsValid() && fBitmap->ColorSpace() == B_RGB32 &&
		fBitmap->Bounds().IntegerWidth() + 1 == width && fBitmap->Bounds().IntegerHeight() + 1 == height) {
		fDoubled = doubled;
		return true;
	}

	// Allocate the replacement before disturbing the current bitmap.
	BBitmap *replacement = new BBitmap(BRect(0, 0, width - 1, height - 1), B_RGB32, false, true);

	if (replacement == nullptr || !replacement->IsValid()) {
		delete replacement;
		return false;
	}

	// The emulator mutex is already held while stopped or paused.
	const bool needLock = fRunning && !fPaused;

	if (needLock && !LockMutex(B_INFINITE_TIMEOUT)) {
		delete replacement;
		return false;
	}

	// Remove the view's references to the previous bitmap.
	if (fView != nullptr) {
		fView->SetDisplayBitmap(nullptr);
		fView->ClearLastFrame();
	}

	BBitmap *previous = fBitmap;

	fBitmap = replacement;
	fBitmapBits = reinterpret_cast<uint8 *>(fBitmap->Bits());
	fDoubled = doubled;

	memset(fBitmapBits, 0, fBitmap->BitsLength());

	// Configure RGB32 windowed scanline rendering.
	if (fFramework == video_framework::BITMAP) {
		SetFrontBuffer(fBitmapBits, B_RGB32, 4, fBitmap->BytesPerRow());
	}

	// The replacement bitmap has no valid frame contents.
	ForceFullBitmapRedraw();

	if (fView != nullptr) {
		fView->SetDisplayBitmap(fBitmap);
	}

	// Preserve immediate redraw behavior while paused.
	if (fPaused && fFramework == video_framework::BITMAP) {
		DrawBitmap();
	} else if (fView != nullptr) {
		fView->Invalidate();
	}

	delete previous;

	if (needLock) {
		UnlockMutex();
	}

	return true;
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnROMInfo
//
// Opens the ROM information window or brings the existing one forward.  New
// interactive tool windows claim tool-input ownership so fullscreen global input
// polling is disabled while the window is open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnROMInfo()
{
	if (fROMInfoWindow) {
		if (fROMInfoWindow->Lock()) {
			if (fROMInfoWindow->IsHidden()) {
				fROMInfoWindow->Show();
			}

			fROMInfoWindow->Activate(true);
			fROMInfoWindow->Unlock();
		}

		return;
	}

	fROMInfoWindow = new ROMInfoWindow(this);
	BeginToolInput();
	fROMInfoWindow->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnQuit
//
// Handles the Quit menu command by asking the application to terminate.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnQuit()
{
	// seeya!
	be_app->PostMessage(B_QUIT_REQUESTED);
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnRun
//
// Starts or resumes normal emulator execution.
//
// A stopped emulator is initialized for normal execution. A debugger-
// controlled suspension is released through DebugResumeExecution(),
// while a normal pause is released through OnPause().
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnRun()
{
	if (!nes::cart.mapper()) {
		return;
	}

	if (!fRunning) {
		StartEmulatorForRunning();
		return;
	}

	if (fDebuggerPausedEmulation || nes::ppu::system_paused) {
		DebugResumeExecution();
		return;
	}

	if (fPaused) {
		OnPause();
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnStop
//
// Stops emulation and retains the emulator mutex until execution is
// restarted.
//
// Stops audio playback, clears the active video target, and synchronizes
// fullscreen menu availability with the stopped execution state.
//
// Both normal pause and debugger-controlled suspension are cleared.
// The CPU disassembly view is reset to the cartridge's RESET vector
// target, discarding any frozen snapshot or manual navigation state.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnStop()
{
	if (fRunning) {
		fRunning = false;

		if (!fPaused) {
			if (!fMutex->Lock(B_INFINITE_TIMEOUT)) {
				fRunning = true;
				return;
			}
		}

		fAudioStream->Stop();

		if (fFramework == video_framework::OVERLAY) {
			ClearBitmap(true);
		} else {
			ClearBitmap(false);
			fView->SetViewColor(0, 0, 0);
		}

		/*
		 * PretendoView keeps a private copy of the last completed frame.
		 * Clear that copy as well, otherwise an invalidate simply redraws
		 * the stale game frame after the front bitmap has been cleared.
		 */
		ClearVideoView();
	}

	/*
	 * Clear both normal pause and debugger-controlled suspension.
	 * The emulator mutex remains retained while execution is stopped.
	 */
	fPaused = false;
	fDebuggerPausedEmulation = false;
	nes::ppu::system_paused = false;

	fEmuMenu->ItemAt(1)->SetMarked(false);

	UpdateFullscreenMenuAvailability();

	/*
	 * Restore the disassembly view to the initial RESET vector context.
	 */
	ResetCPUDisasmWindow(fCPUDisasmWindow);
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnPause
//
// Toggles emulator pause state by acquiring or releasing the emulator mutex
// and stopping or restarting host audio playback.
//
// Fullscreen menu availability is synchronized after the pause-state
// transition using the unified emulator execution-state policy.
//
// Fullscreen entry remains prohibited during normal Pause and
// debugger-controlled suspension.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnPause()
{
	if (!fRunning) {
		return;
	}

	if (fPaused) {
		/*
		 * Resume emulation.
		 */
		fMutex->Unlock();

		fPaused = false;

		fEmuMenu->ItemAt(1)->SetMarked(false);
		fAudioStream->Start();
	} else {
		/*
		 * Pause emulation.
		 *
		 * Keep the emulator mutex acquired until emulation
		 * resumes.
		 */
		if (!fMutex->Lock()) {
			return;
		}

		fPaused = true;

		fEmuMenu->ItemAt(1)->SetMarked(true);
		fAudioStream->Stop();
	}

	UpdateFullscreenMenuAvailability();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnSoftReset
//
// Performs a soft reset while the emulator is running or paused.
//
// During a normal pause, the emulator mutex is already held by the
// main window. Perform the reset without reacquiring the mutex,
// then resume normal execution.
//
// During debugger-induced suspension, acquire the emulator mutex,
// perform the reset, and release the mutex before invoking the
// debugger resume mechanism.
//
// Configured breakpoints and watchpoints are preserved. Any subsequent
// qualifying breakpoint condition may suspend execution again.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnSoftReset()
{
	if (!fRunning || !nes::cart.mapper()) {
		return;
	}

	const bool needLock = !fPaused;

	if (needLock && !LockMutex(B_INFINITE_TIMEOUT)) {
		return;
	}

	const bool resumeDebuggerAfterReset = fDebuggerPausedEmulation || nes::ppu::system_paused;
	const bool resumeNormalAfterReset = fPaused && !resumeDebuggerAfterReset;

	reset(nes::reset_type::soft);
	ClearAudioStaging();

	if (needLock) {
		UnlockMutex();
	}

	if (resumeDebuggerAfterReset) {
		DebugResumeExecution();
	} else if (resumeNormalAfterReset) {
		OnPause();
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnHardReset
//
// Performs a hard reset while the emulator is running or paused.
//
// During a normal pause, the emulator mutex is already held by the
// main window. Perform the reset without reacquiring the mutex,
// then resume normal execution.
//
// During debugger-induced suspension, acquire the emulator mutex,
// perform the reset, and release the mutex before invoking the
// debugger resume mechanism.
//
// Configured breakpoints and watchpoints are preserved. Any subsequent
// qualifying breakpoint condition may suspend execution again.
//
// Reset requests are ignored while the emulator is stopped.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnHardReset()
{
	if (!fRunning || !nes::cart.mapper()) {
		return;
	}

	const bool needLock = !fPaused;

	if (needLock && !LockMutex(B_INFINITE_TIMEOUT)) {
		return;
	}

	const bool resumeDebuggerAfterReset = fDebuggerPausedEmulation || nes::ppu::system_paused;
	const bool resumeNormalAfterReset = fPaused && !resumeDebuggerAfterReset;

	reset(nes::reset_type::hard);
	ClearAudioStaging();

	if (needLock) {
		UnlockMutex();
	}

	if (resumeDebuggerAfterReset) {
		DebugResumeExecution();
	} else if (resumeNormalAfterReset) {
		OnPause();
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnConfigureInput
//
// Opens the input configuration window or brings the existing one forward.  New
// interactive tool windows claim tool-input ownership so fullscreen global input
// polling is disabled while the window is open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnConfigureInput()
{
	if (fInputWindow) {
		if (fInputWindow->Lock()) {
			if (fInputWindow->IsHidden())
				fInputWindow->Show();

			fInputWindow->Activate(true);
			fInputWindow->Unlock();
		}

		return;
	}

	fInputWindow = new InputWindow(this);
	BeginToolInput();
	fInputWindow->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnSetRomDirectory
//
// Opens the directory-selection panel used to choose the default ROM directory.
//
// The panel is created lazily and reused on subsequent requests so repeated menu
// selections do not allocate additional BFilePanel instances.
//
// Before the panel is shown, its starting directory is reset to the currently
// configured ROM directory.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnSetRomDirectory()
{
	delete fROMDirectoryPanel;
	fROMDirectoryPanel = nullptr;

	fROMDirectoryPanel = new BFilePanel(B_OPEN_PANEL, nullptr, nullptr, B_DIRECTORY_NODE,
										false, new BMessage(messages::RECV_ROM_DIR), nullptr,
										true, true);

	fROMDirectoryPanel->SetTarget(BMessenger(nullptr, this));
	fROMDirectoryPanel->Window()->SetTitle("Choose a Directory" B_UTF8_ELLIPSIS);

	fROMDirectoryPanel->SetPanelDirectory(fROMDirectory);
	fROMDirectoryPanel->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnAdjustPalette
//
// Opens the interactive palette adjustment window or brings the existing one
// forward.  This path uses the normal notifying PaletteWindow constructor and
// claims tool-input ownership while the window is open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnAdjustPalette()
{

	if (fPaletteWindow) {
		if (fPaletteWindow->Lock()) {
			if (fPaletteWindow->IsHidden()) {
				fPaletteWindow->Show();
			}

			fPaletteWindow->Activate(true);
			fPaletteWindow->Unlock();
		}

		return;
	}

	fPaletteWindow = new PaletteWindow(this);
	BeginToolInput();
	fPaletteWindow->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewPatternTable1
//
// Opens pattern table window 1, or brings the existing window forward.  New
// windows claim tool-input ownership and are connected to open name table views.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewPatternTable1()
{
	if (fPatternTable1Window) {
		if (fPatternTable1Window->Lock()) {
			if (fPatternTable1Window->IsHidden()) {
				fPatternTable1Window->Show();
			}

			fPatternTable1Window->Activate(true);
			fPatternTable1Window->Unlock();
		}

		return;
	}

	fPatternTable1Window = new PatternTableWindow(this, 0);
	BeginToolInput();
	fPatternTable1Window->Show();

	ConnectDebugViews();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewPatternTable2
//
// Opens pattern table window 2, or brings the existing window forward.  New
// windows claim tool-input ownership and are connected to open name table views.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewPatternTable2()
{
	if (fPatternTable2Window) {
		if (fPatternTable2Window->Lock()) {
			if (fPatternTable2Window->IsHidden()) {
				fPatternTable2Window->Show();
			}

			fPatternTable2Window->Activate(true);
			fPatternTable2Window->Unlock();
		}

		return;
	}

	fPatternTable2Window = new PatternTableWindow(this, 1);
	BeginToolInput();
	fPatternTable2Window->Show();

	ConnectDebugViews();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewNameTable1
//
// Opens name table window 1, or brings the existing window forward.  The window
// is connected to the current pattern table windows and claims tool-input
// ownership while open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewNameTable1()
{
	if (fNameTable1Window) {
		if (fNameTable1Window->Lock()) {
			if (fNameTable1Window->IsHidden()) {
				fNameTable1Window->Show();
			}

			fNameTable1Window->Activate(true);
			fNameTable1Window->Unlock();
		}

		return;
	}

	fNameTable1Window = new NameTableWindow(this, 0, fPatternTable1Window, fPatternTable2Window);

	BeginToolInput();
	fNameTable1Window->Show();

	ConnectDebugViews();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewNameTable2
//
// Opens name table window 2, or brings the existing window forward.  The window
// is connected to the current pattern table windows and claims tool-input
// ownership while open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewNameTable2()
{
	if (fNameTable2Window) {
		if (fNameTable2Window->Lock()) {
			if (fNameTable2Window->IsHidden()) {
				fNameTable2Window->Show();
			}

			fNameTable2Window->Activate(true);
			fNameTable2Window->Unlock();
		}

		return;
	}

	fNameTable2Window = new NameTableWindow(this, 1, fPatternTable1Window, fPatternTable2Window);

	BeginToolInput();
	fNameTable2Window->Show();

	ConnectDebugViews();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewNameTable3
//
// Opens name table window 3, or brings the existing window forward.  The window
// is connected to the current pattern table windows and claims tool-input
// ownership while open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewNameTable3()
{
	if (fNameTable3Window) {
		if (fNameTable3Window->Lock()) {
			if (fNameTable3Window->IsHidden()) {
				fNameTable3Window->Show();
			}

			fNameTable3Window->Activate(true);
			fNameTable3Window->Unlock();
		}

		return;
	}

	fNameTable3Window = new NameTableWindow(this, 2, fPatternTable1Window, fPatternTable2Window);

	BeginToolInput();
	fNameTable3Window->Show();

	ConnectDebugViews();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewNameTable4
//
// Opens name table window 4, or brings the existing window forward.  The window
// is connected to the current pattern table windows and claims tool-input
// ownership while open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewNameTable4()
{
	if (fNameTable4Window) {
		if (fNameTable4Window->Lock()) {
			if (fNameTable4Window->IsHidden()) {
				fNameTable4Window->Show();
			}

			fNameTable4Window->Activate(true);
			fNameTable4Window->Unlock();
		}

		return;
	}

	fNameTable4Window = new NameTableWindow(this, 3, fPatternTable1Window, fPatternTable2Window);

	BeginToolInput();
	fNameTable4Window->Show();

	ConnectDebugViews();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnAudioSquare1
//
// Toggles the APU square 1 channel menu state and mutes or unmutes that channel.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnAudioSquare1()
{
	bool marked = fAudioMenu->ItemAt(nes::apu::SQUARE1)->IsMarked();
	marked = ! marked;
	(fAudioMenu->ItemAt(nes::apu::SQUARE1))->SetMarked(marked);

	if (marked) {
		nes::apu::unmute_channel(nes::apu::SQUARE1);
	} else {
		nes::apu::mute_channel(nes::apu::SQUARE1);
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnAudioSquare2
//
// Toggles the APU square 2 channel menu state and mutes or unmutes that channel.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnAudioSquare2()
{
	bool marked = fAudioMenu->ItemAt(nes::apu::SQUARE2)->IsMarked();
	marked = ! marked;
	(fAudioMenu->ItemAt(nes::apu::SQUARE2))->SetMarked(marked);

	if (marked) {
		nes::apu::unmute_channel(nes::apu::SQUARE2);
	} else {
		nes::apu::mute_channel(nes::apu::SQUARE2);
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnAudioTriangle
//
// Toggles the APU triangle channel menu state and mutes or unmutes that channel.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnAudioTriangle()
{
	bool marked = fAudioMenu->ItemAt(nes::apu::TRIANGLE)->IsMarked();
	marked = ! marked;
	(fAudioMenu->ItemAt(nes::apu::TRIANGLE))->SetMarked(marked);

	if (marked) {
		nes::apu::unmute_channel(nes::apu::TRIANGLE);
	} else {
		nes::apu::mute_channel(nes::apu::TRIANGLE);
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnAudioNoise
//
// Toggles the APU noise channel menu state and mutes or unmutes that channel.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnAudioNoise()
{
	bool marked = fAudioMenu->ItemAt(nes::apu::NOISE)->IsMarked();
	marked = ! marked;
	(fAudioMenu->ItemAt(nes::apu::NOISE))->SetMarked(marked);

	if (marked) {
		nes::apu::unmute_channel(nes::apu::NOISE);
	} else {
		nes::apu::mute_channel(nes::apu::NOISE);
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnAudioDMC
//
// Toggles the APU DMC/DPCM channel menu state and mutes or unmutes that channel.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnAudioDMC()
{
	bool marked = fAudioMenu->ItemAt(nes::apu::DPCM)->IsMarked();
	marked = ! marked;
	(fAudioMenu->ItemAt(nes::apu::DPCM))->SetMarked(marked);

	if (marked) {
		nes::apu::unmute_channel(nes::apu::DPCM);
	} else {
		nes::apu::mute_channel(nes::apu::DPCM);
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnExpansionAudio
//
// Toggles one mapper-provided expansion-audio channel.
//
// The selected channel index is carried in the menu item's message.  Muting is
// delegated entirely to the active mapper so the main window does not need to
// know which expansion-audio chip is present.
//
// Parameters:
//   message - Menu message containing the expansion channel index.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnExpansionAudio (BMessage *message)
{
	if (message == nullptr) {
		return;
	}

	int32 channel = -1;

	if (message->FindInt32("channel", &channel) != B_OK) {
		return;
	}

	if (channel < 0) {
		return;
	}

	Mapper *mapper = nes::cart.mapper();

	if (mapper == nullptr) {
		return;
	}

	const size_t channelIndex = static_cast<size_t>(channel);

	if (channelIndex >= mapper->audio_channel_count()) {
		return;
	}

	const bool muted = mapper->audio_channel_muted(channelIndex);
	mapper->set_audio_channel_muted(channelIndex, !muted);

	UpdateExpansionAudioMenu();
}


// -----------------------------------------------------------------------------
// PretendoWindow::UpdateExpansionAudioMenu
//
// Rebuilds the expansion-audio submenu from the currently loaded mapper.
//
// The mapper supplies the number of independently controllable audio channels,
// their display names, and their current mute states.  This keeps the main menu
// generic and allows future expansion-audio implementations to appear without
// adding chip-specific menu code.
//
// A checked item means that the channel is audible.  An unchecked item means
// that the channel is muted.
// -----------------------------------------------------------------------------
void
PretendoWindow::UpdateExpansionAudioMenu()
{
	if (fExpansionAudioMenu == nullptr) {
		return;
	}

	while (fExpansionAudioMenu->CountItems() > 0) {
		BMenuItem *item = fExpansionAudioMenu->RemoveItem(static_cast<int32>(0));
		delete item;
	}

	Mapper *mapper = nes::cart.mapper();

	if (mapper == nullptr) {
		fExpansionAudioMenu->SetEnabled(false);
		return;
	}

	const size_t channelCount = mapper->audio_channel_count();

	if (channelCount == 0) {
		fExpansionAudioMenu->SetEnabled(false);
		return;
	}

	for (size_t channel = 0; channel < channelCount; ++channel) {
		const char *name = mapper->audio_channel_name(channel);

		if (name == nullptr) {
			continue;
		}

		BMessage *message = new BMessage(messages::ENABLE_EXP);
		message->AddInt32("channel", static_cast<int32>(channel));

		BMenuItem *item = new BMenuItem(name, message);
		item->SetMarked(!mapper->audio_channel_muted(channel));
		fExpansionAudioMenu->AddItem(item);
	}

	fExpansionAudioMenu->SetEnabled(fExpansionAudioMenu->CountItems() > 0);
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnReceiveRomDirectory
//
// Stores the selected ROM directory from a file-panel message, or falls back to
// /boot/home when the message does not contain a valid ref.
//
// Parameters:
//   message - Directory-selection message from the ROM directory panel.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnReceiveRomDirectory (BMessage *message)
{
	entry_ref ref;

	if (message->FindRef("refs", 0, &ref) == B_OK) {
		BEntry entry;
		BPath path;

		entry.SetTo(&ref, true);
		entry.GetPath(&path);
		fROMDirectory = path.Path();
	} else {
		fROMDirectory = "/boot/home";
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewPaletteDebugger
//
// Opens the palette debugger window or brings the existing one forward.  New
// interactive tool windows claim tool-input ownership so fullscreen global input
// polling is disabled while the window is open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewPaletteDebugger()
{
	// If the Palette Viewer already exists, do not toggle it closed.
	// Bring it forward instead.
	if (fPaletteDebugWindow) {
		if (fPaletteDebugWindow->Lock()) {
			if (fPaletteDebugWindow->IsHidden()) {
				fPaletteDebugWindow->Show();
			}

			fPaletteDebugWindow->Activate(true);
			fPaletteDebugWindow->Unlock();
		}

		return;
	}

	fPaletteDebugWindow = new PaletteDebugWindow(this);
	BeginToolInput();
	fPaletteDebugWindow->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewOAMDebugger
//
// Opens the OAM debugger window or brings the existing one forward.  New
// interactive tool windows claim tool-input ownership so fullscreen global input
// polling is disabled while the window is open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewOAMDebugger()
{
	if (fOAMDebugWindow) {
		if (fOAMDebugWindow->Lock()) {
			if (fOAMDebugWindow->IsHidden()) {
				fOAMDebugWindow->Show();
			}

			fOAMDebugWindow->Activate(true);
			fOAMDebugWindow->Unlock();
		}

		return;
	}

	fOAMDebugWindow = new OAMDebugWindow(this);
	BeginToolInput();
	fOAMDebugWindow->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewPPUStatusWindow
//
// Opens the PPU status window or brings the existing one forward.  New
// interactive tool windows claim tool-input ownership so fullscreen global input
// polling is disabled while the window is open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewPPUStatusWindow()
{
	if (fPPUStatusWindow) {
		if (fPPUStatusWindow->Lock()) {
			if (fPPUStatusWindow->IsHidden()) {
				fPPUStatusWindow->Show();
			}

			fPPUStatusWindow->Activate(true);
			fPPUStatusWindow->Unlock();
		}

		return;
	}

	fPPUStatusWindow = new PPUStatusWindow(this);
	BeginToolInput();
	fPPUStatusWindow->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewPPUWriteLogWindow
//
// Opens the PPU write-log window or brings the existing one forward.  New
// interactive tool windows claim tool-input ownership so fullscreen global input
// polling is disabled while the window is open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewPPUWriteLogWindow()
{
	if (fPPUWriteLogWindow) {
		if (fPPUWriteLogWindow->Lock()) {
			if (fPPUWriteLogWindow->IsHidden()) {
				fPPUWriteLogWindow->Show();
			}

			fPPUWriteLogWindow->Activate(true);
			fPPUWriteLogWindow->Unlock();
		}

		return;
	}

	fPPUWriteLogWindow = new PPUWriteLogWindow(this);
	BeginToolInput();
	fPPUWriteLogWindow->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewPPUMemoryWindow
//
// Opens the PPU memory window or brings the existing one forward.  New
// interactive tool windows claim tool-input ownership so fullscreen global input
// polling is disabled while the window is open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewPPUMemoryWindow()
{
	if (fPPUMemoryWindow) {
		if (fPPUMemoryWindow->Lock()) {
			if (fPPUMemoryWindow->IsHidden()) {
				fPPUMemoryWindow->Show();
			}

			fPPUMemoryWindow->Activate(true);
			fPPUMemoryWindow->Unlock();
		}

		return;
	}

	fPPUMemoryWindow = new PPUMemoryWindow(this);
	BeginToolInput();
	fPPUMemoryWindow->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewCPUStatusWindow
//
// Opens the CPU status window or brings the existing one forward.  New
// interactive tool windows claim tool-input ownership so fullscreen global input
// polling is disabled while the window is open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewCPUStatusWindow()
{
	if (fCPUStatusWindow) {
		if (fCPUStatusWindow->Lock()) {
			if (fCPUStatusWindow->IsHidden()) {
				fCPUStatusWindow->Show();
			}

			fCPUStatusWindow->Activate(true);
			fCPUStatusWindow->Unlock();
		}

		return;
	}

	fCPUStatusWindow = new CPUStatusWindow(this);
	BeginToolInput();
	fCPUStatusWindow->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewCPUDisasmWindow
//
// Opens the CPU Disassembly debugger window or brings the existing window
// to the foreground if it is already open.
//
// A newly created window claims tool-input ownership while it remains open.
//
// Updates global CPU debugger activation after opening or activating
// the window.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewCPUDisasmWindow()
{
	if (fCPUDisasmWindow) {
		if (fCPUDisasmWindow->Lock()) {
			if (fCPUDisasmWindow->IsHidden()) {
				fCPUDisasmWindow->Show();
			}

			fCPUDisasmWindow->Activate(true);
			fCPUDisasmWindow->Unlock();
		}

		UpdateDebuggerActivation();
		return;
	}

	fCPUDisasmWindow = new CPUDisasmWindow(this);
	BeginToolInput();
	fCPUDisasmWindow->Show();

	UpdateDebuggerActivation();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewCPUMemoryWindow
//
// Opens the CPU Memory debugger window or brings the existing window to the
// foreground if it is already open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewCPUMemoryWindow()
{
	if (fCPUMemoryWindow) {
		if (fCPUMemoryWindow->Lock()) {
			if (fCPUMemoryWindow->IsHidden()) {
				fCPUMemoryWindow->Show();
			}

			fCPUMemoryWindow->Activate(true);
			fCPUMemoryWindow->Unlock();
		}

		return;
	}

	fCPUMemoryWindow = new CPUMemoryWindow(this);
	BeginToolInput();
	fCPUMemoryWindow->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewCPUTraceWindow
//
// Opens the CPU Trace debugger window or brings the existing window to the
// foreground if it is already open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewCPUTraceWindow()
{
	if (fCPUTraceWindow) {
		if (fCPUTraceWindow->Lock()) {
			if (fCPUTraceWindow->IsHidden()) {
				fCPUTraceWindow->Show();
			}

			fCPUTraceWindow->Activate(true);
			fCPUTraceWindow->Unlock();
		}

		return;
	}

	fCPUTraceWindow = new CPUTraceWindow(this);

	BeginToolInput();

	fCPUTraceWindow->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewStackWindow
//
// Opens the Stack debugger window or brings the existing window to the
// foreground if it is already open.
//
// A newly created window claims tool-input ownership while it remains open.
//
// Updates global CPU debugger activation so configured stack BreakPoints
// can suspend emulation while the debugger is available.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewStackWindow()
{
	if (fStackWindow) {
		if (fStackWindow->Lock()) {
			if (fStackWindow->IsHidden()) {
				fStackWindow->Show();
			}

			fStackWindow->Activate(true);
			fStackWindow->Unlock();
		}

		UpdateDebuggerActivation();
		return;
	}

	fStackWindow = new StackWindow(this);

	BeginToolInput();

	fStackWindow->Show();

	UpdateDebuggerActivation();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewZeroPageWindow
//
// Opens the Zero Page debugger window or brings the existing window to the
// foreground if it is already open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewZeroPageWindow()
{
	if (fZeroPageWindow) {
		if (fZeroPageWindow->Lock()) {
			if (fZeroPageWindow->IsHidden()) {
				fZeroPageWindow->Show();
			}

			fZeroPageWindow->Activate(true);
			fZeroPageWindow->Unlock();
		}

		return;
	}

	fZeroPageWindow = new ZeroPageWindow(this);

	BeginToolInput();

	fZeroPageWindow->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewBreakPointWindow
//
// Opens the BreakPoint Manager window or brings the existing window to
// the foreground if it is already open.
//
// A newly created window claims tool-input ownership while it remains open.
//
// Updates global CPU debugger activation so configured BreakPoints and
// watchpoints can suspend emulation while the debugger is available.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewBreakPointWindow()
{
	if (fBreakPointWindow) {
		if (fBreakPointWindow->Lock()) {
			if (fBreakPointWindow->IsHidden()) {
				fBreakPointWindow->Show();
			}

			fBreakPointWindow->Activate(true);
			fBreakPointWindow->Unlock();
		}

		UpdateDebuggerActivation();
		return;
	}

	fBreakPointWindow = new BreakPointWindow(this);
	BeginToolInput();
	fBreakPointWindow->Show();

	UpdateDebuggerActivation();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewAPUStatusWindow
//
// Opens the APU Status debugger window or brings the existing window forward.
// A newly created window claims tool-input ownership while it remains open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewAPUStatusWindow()
{
	if (fAPUStatusWindow) {
		if (fAPUStatusWindow->Lock()) {
			if (fAPUStatusWindow->IsHidden()) {
				fAPUStatusWindow->Show();
			}

			fAPUStatusWindow->Activate(true);
			fAPUStatusWindow->Unlock();
		}

		return;
	}

	fAPUStatusWindow = new APUStatusWindow(this);
	BeginToolInput();
	fAPUStatusWindow->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewAPUWriteLogWindow
//
// Opens the APU Write Log debugger window or brings the existing window to the
// foreground if it is already open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewAPUWriteLogWindow()
{
	if (fAPUWriteLogWindow) {
		if (fAPUWriteLogWindow->Lock()) {
			if (fAPUWriteLogWindow->IsHidden()) {
				fAPUWriteLogWindow->Show();
			}

			fAPUWriteLogWindow->Activate(true);
			fAPUWriteLogWindow->Unlock();
		}

		return;
	}

	fAPUWriteLogWindow = new APUWriteLogWindow(this);
	BeginToolInput();
	fAPUWriteLogWindow->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewAPUExplorerWindow
//
// Opens the APU Explorer debugger window or brings the existing window to the
// foreground if it is already open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewAPUExplorerWindow()
{
	if (fAPUExplorerWindow) {
		if (fAPUExplorerWindow->Lock()) {
			if (fAPUExplorerWindow->IsHidden()) {
				fAPUExplorerWindow->Show();
			}

			fAPUExplorerWindow->Activate(true);
			fAPUExplorerWindow->Unlock();
		}

		return;
	}

	fAPUExplorerWindow = new APUExplorerWindow(this);
	BeginToolInput();
	fAPUExplorerWindow->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewAPUScopeWindow
//
// Opens the APU Scope debugger window or brings the existing window to the
// foreground if it is already open.
//
// The window participates in debugger ToolInput handling so emulator input is
// suppressed while the floating debugger tool has focus.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewAPUScopeWindow()
{
	if (fAPUScopeWindow) {
		if (fAPUScopeWindow->Lock()) {
			if (fAPUScopeWindow->IsHidden()) {
				fAPUScopeWindow->Show();
			}

			fAPUScopeWindow->Activate(true);
			fAPUScopeWindow->Unlock();
		}

		return;
	}

	fAPUScopeWindow = new APUScopeWindow(this);
	BeginToolInput();
	fAPUScopeWindow->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewAPUFrameSequencerWindow
//
// Opens the APU Frame Sequencer debugger window or brings the existing window to
// the foreground if it is already open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewAPUFrameSequencerWindow()
{
	if (fAPUFrameSequencerWindow) {
		if (fAPUFrameSequencerWindow->Lock()) {
			if (fAPUFrameSequencerWindow->IsHidden()) {
				fAPUFrameSequencerWindow->Show();
			}

			fAPUFrameSequencerWindow->Activate(true);
			fAPUFrameSequencerWindow->Unlock();
		}

		return;
	}

	fAPUFrameSequencerWindow = new APUFrameSequencerWindow(this);
	BeginToolInput();
	fAPUFrameSequencerWindow->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::OnViewMapperExplorerWindow
//
// Opens the Mapper Explorer debugger window or brings the existing window to
// the foreground if it is already open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OnViewMapperExplorerWindow()
{
	if (fMapperExplorerWindow) {
		if (fMapperExplorerWindow->Lock()) {
			if (fMapperExplorerWindow->IsHidden()) {
				fMapperExplorerWindow->Show();
			}

			fMapperExplorerWindow->Activate(true);
			fMapperExplorerWindow->Unlock();
		}

		return;
	}

	fMapperExplorerWindow = new MapperExplorerWindow(this);
	BeginToolInput();
	fMapperExplorerWindow->Show();
}


// -----------------------------------------------------------------------------
// PretendoWindow::ROMInfoWindowClosed
//
// Releases tool-input ownership for the ROM Info window and clears the stored
// window pointer after the window has closed.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::ROMInfoWindowClosed()
{
	EndToolInput();
	fROMInfoWindow = nullptr;
}


// -----------------------------------------------------------------------------
// PretendoWindow::PaletteWindowClosed
//
// Releases tool-input ownership for the palette window and clears the
// stored window pointer.  This is called by the child window as it closes.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::PaletteWindowClosed()
{
	EndToolInput();
	fPaletteWindow = nullptr;
}


// -----------------------------------------------------------------------------
// PretendoWindow::InputWindowClosed
//
// Releases tool-input ownership for the input configuration window and clears
// the stored window pointer.  This is called by the child window as it closes.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::InputWindowClosed()
{
	EndToolInput();
	fInputWindow = nullptr;
}


// -----------------------------------------------------------------------------
// PretendoWindow::PatternTable1WindowClosed
//
// Releases tool-input ownership for the first Pattern Table window and clears the
// stored window pointer.  This is called by the child window as it closes.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::PatternTable1WindowClosed()
{
	EndToolInput();
	fPatternTable1Window = nullptr;

	ConnectDebugViews();
}


// -----------------------------------------------------------------------------
// PretendoWindow::PatternTable2WindowClosed
//
// Releases tool-input ownership for the second Pattern Table window and clears the
// stored window pointer.  This is called by the child window as it closes.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::PatternTable2WindowClosed()
{
	EndToolInput();
	fPatternTable2Window = nullptr;

	ConnectDebugViews();
}


// -----------------------------------------------------------------------------
// PretendoWindow::NameTableWindowClosed
//
// Releases tool-input ownership for the specified Name Table debugger window
// and clears the corresponding stored window pointer.
//
// Parameters:
//   which - Name-table window index:
//             0 = $2000
//             1 = $2400
//             2 = $2800
//             3 = $2C00
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::NameTableWindowClosed (int32 which)
{
	EndToolInput();

	switch (which) {
		case 0:
			fNameTable1Window = nullptr;
			break;

		case 1:
			fNameTable2Window = nullptr;
			break;

		case 2:
			fNameTable3Window = nullptr;
			break;

		case 3:
			fNameTable4Window = nullptr;
			break;

		default:
			break;
	}
}

// -----------------------------------------------------------------------------
// PretendoWindow::PaletteDebugWindowClosed
//
// Releases tool-input ownership for the palette debug window and clears the
// stored window pointer.  This is called by the child window as it closes.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::PaletteDebugWindowClosed()
{
	EndToolInput();
	fPaletteDebugWindow = nullptr;
}


// -----------------------------------------------------------------------------
// PretendoWindow::OAMDebugWindowClosed
//
// Releases tool-input ownership for the OAM Debugger window and clears the
// stored window pointer.  This is called by the child window as it closes.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::OAMDebugWindowClosed()
{
	EndToolInput();
	fOAMDebugWindow = nullptr;
}


// -----------------------------------------------------------------------------
// PretendoWindow::PPUStatusWindowClosed
//
// Releases tool-input ownership for the PPU Status window and clears the
// stored window pointer.  This is called by the child window as it closes.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::PPUStatusWindowClosed()
{
	EndToolInput();
	fPPUStatusWindow = nullptr;
}


// -----------------------------------------------------------------------------
// PretendoWindow::PPUWriteLogWindowClosed
//
// Releases tool-input ownership for the PPU Write Log window and clears the
// stored window pointer.  This is called by the child window as it closes.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::PPUWriteLogWindowClosed()
{
	EndToolInput();
	fPPUWriteLogWindow = nullptr;
}


// -----------------------------------------------------------------------------
// PretendoWindow::PPUMemoryWindowClosed
//
// Releases tool-input ownership for the PPU Memory window and clears the
// stored window pointer.  This is called by the child window as it closes.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::PPUMemoryWindowClosed()
{
	EndToolInput();
	fPPUMemoryWindow = nullptr;
}


// -----------------------------------------------------------------------------
// PretendoWindow::CPUStatusWindowClosed
//
// Releases tool-input ownership for the CPU Status window and clears the
// stored window pointer.  This is called by the child window as it closes.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::CPUStatusWindowClosed()
{
	EndToolInput();
	fCPUStatusWindow = nullptr;
}


// -----------------------------------------------------------------------------
// PretendoWindow::CPUMemoryWindowClosed
//
// Releases tool-input ownership for the CPU Memory window and clears the stored
// window pointer.  This is called by the child window as it closes.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::CPUMemoryWindowClosed()
{
	EndToolInput();
	fCPUMemoryWindow = nullptr;
}


// -----------------------------------------------------------------------------
// PretendoWindow::CPUTraceWindowClosed
//
// Handles CPU trace window close notification.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::CPUTraceWindowClosed()
{
	EndToolInput();
	fCPUTraceWindow = nullptr;
}


// -----------------------------------------------------------------------------
// PretendoWindow::StackWindowClosed
//
// Clears the stored Stack debugger window pointer and releases its
// tool-input ownership.
//
// Updates global CPU debugger activation after the window closes.
// If no execution-related debugger windows remain available, debugger
// stops are suppressed and any debugger-controlled suspension is released.
//
// Normal emulator pause and stopped emulation are preserved.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::StackWindowClosed()
{
	fStackWindow = nullptr;
	EndToolInput();

	UpdateDebuggerActivation();
}


// -----------------------------------------------------------------------------
// PretendoWindow::ZeroPageWindowClosed
//
// Clears the Zero Page debugger window pointer after the window closes.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::ZeroPageWindowClosed()
{
	EndToolInput();
	fZeroPageWindow = nullptr;
}


// -----------------------------------------------------------------------------
// PretendoWindow::BreakPointWindowClosed
//
// Clears the stored BreakPoint Manager window pointer and releases its
// tool-input ownership.
//
// Updates global CPU debugger activation after the window closes.
// If no execution-related debugger windows remain available, debugger
// stops are suppressed and any debugger-controlled suspension is released.
//
// Configured BreakPoints, watchpoints, and accumulated hit counters
// are preserved.
//
// Normal emulator pause and stopped emulation are preserved.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::BreakPointWindowClosed()
{
	fBreakPointWindow = nullptr;
	EndToolInput();

	UpdateDebuggerActivation();
}


// -----------------------------------------------------------------------------
// PretendoWindow::APUStatusWindowClosed
//
// Clears the stored APU Status window pointer after the debugger window closes.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::APUStatusWindowClosed()
{
	EndToolInput();
	fAPUStatusWindow = nullptr;
}


// -----------------------------------------------------------------------------
// PretendoWindow::APUWriteLogWindowClosed
//
// Releases tool-input ownership for the APU Write Log window and clears the
// stored window pointer after the window has closed.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::APUWriteLogWindowClosed()
{
	EndToolInput();
	fAPUWriteLogWindow = nullptr;
}


// -----------------------------------------------------------------------------
// PretendoWindow::APUExplorerWindowClosed
//
// Releases tool-input ownership for the APU Explorer window and clears the
// stored window pointer after the window has closed.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::APUExplorerWindowClosed()
{
	EndToolInput();
	fAPUExplorerWindow = nullptr;
}


// -----------------------------------------------------------------------------
// PretendoWindow::APUScopeWindowClosed
//
// Handles notification that the APU Scope debugger window has closed.
//
// The stored window pointer is cleared and the matching ToolInput reference is
// released.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::APUScopeWindowClosed()
{
	EndToolInput();
	fAPUScopeWindow = nullptr;
}


// -----------------------------------------------------------------------------
// PretendoWindow::APUFrameSequencerWindowClosed
//
// Handles notification that the APU Frame Sequencer debugger window has
// closed.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::APUFrameSequencerWindowClosed()
{
	EndToolInput();
	fAPUFrameSequencerWindow = nullptr;
}


// -----------------------------------------------------------------------------
// PretendoWindow::MapperExplorerWindowClosed
//
// Releases tool-input ownership for the Mapper Explorer window and clears the
// stored window pointer after the window has closed.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::MapperExplorerWindowClosed()
{
	EndToolInput();
	fMapperExplorerWindow = nullptr;
}



void
PretendoWindow::RenderLine8 (uint8 *dest, const uint32 *source)
{
	// Convert one NES scanline to 8-bit indexed color.
	//
	// Bits 0-5 contain the NES color index.
	// Bits 6-8 contain the color-emphasis state.

	for (int32 x = 0; x < screen_size::WIDTH; ++x) {
		const uint32 pixel = source[x];
		const uint32 color = pixel & 0x3f;
		const uint32 intensity = (pixel >> 6) & 0x07;
		const uint8 *palette = reinterpret_cast<const uint8 *>(fMappedPalette[intensity]);

		dest[x] = palette[color];
	}
}


void
PretendoWindow::RenderLine16 (uint8 *dest, const uint32 *source)
{
	// Convert one NES scanline to RGB565.
	// Select the emphasis palette independently for each pixel.

	uint16 *output = reinterpret_cast<uint16 *>(dest);

	for (int32 x = 0; x < screen_size::WIDTH; ++x) {
		const uint32 pixel = source[x];
		const uint32 color = pixel & 0x3f;
		const uint32 intensity = (pixel >> 6) & 0x07;
		const uint16 *palette = reinterpret_cast<const uint16 *>(fMappedPalette[intensity]);

		output[x] = palette[color];
	}
}


void
PretendoWindow::RenderLine32 (uint8 *dest, const uint32 *source)
{
	// Convert one NES scanline to RGB32.
	// Select the emphasis palette independently for each pixel.

	uint32 *output = reinterpret_cast<uint32 *>(dest);

	for (int32 x = 0; x < screen_size::WIDTH; ++x) {
		const uint32 pixel = source[x];
		const uint32 color = pixel & 0x3f;
		const uint32 intensity = (pixel >> 6) & 0x07;
		const uint32 *palette = reinterpret_cast<const uint32 *>(fMappedPalette[intensity]);

		output[x] = palette[color];
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::ClearDirty
//
// Performs the deferred dirty-buffer clear/toggle operation used by the legacy
// dirty blitters to force pending screen updates.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::ClearDirty()
{
	// clear dirty buffer
	uint32 *start = reinterpret_cast<uint32 *>(fDirtyBuffer.bits);
	uint32 *end = reinterpret_cast<uint32 *>(fDirtyBuffer.bits) +
				  (screen_size::WIDTH*2) * (screen_size::HEIGHT*2);

	if (fClear > 0) {
		while (start < end) {
			*start++ ^= 0xffffffff;
		}

		fClear--;
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::ClearBitmap
//
// Clears either the overlay bitmap or the normal windowed bitmap to the proper
// blank video value for its color format.
//
// Parameters:
//   overlay - true to clear the overlay bitmap, false to clear the BBitmap.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::ClearBitmap (bool overlay)
{
	// clear any bitmaps used for rendering
	if (overlay) {
		uint8 *bits = fOverlayBits;
		for (int32 y = 0; y < PretendoWindow::screen_size::HEIGHT; y++) {
			for (int32 row = 0; row < fOverlayBitmap->BytesPerRow(); row += 2) {
				*(uint16 *)(bits+row) = (128 << 8) | (16 >> 0);
			}

			bits += fOverlayBitmap->BytesPerRow();
		}
	} else {
		memset(fBitmapBits, 0x0, fBitmap->BitsLength());
	}
}



// -----------------------------------------------------------------------------
// PretendoWindow::SetRenderer
//
// Selects the scanline renderer and mapped palette tables for the active front
// buffer color space.
//
// Parameters:
//   cs - Color space of the active front buffer.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::SetRenderer (color_space cs)
{
	// Select the scanline renderer and mapped palette tables
	// for the active framebuffer color space.

	switch (cs) {
	default:
	case B_CMAP8:
		for (int32 i = 0; i < 8; ++i) {
			fMappedPalette[i] = reinterpret_cast<uint8 *>(&fPalette8[i]);
		}

		LineRenderer = &PretendoWindow::RenderLine8;
		break;

	case B_RGB16:
		for (int32 i = 0; i < 8; ++i) {
			fMappedPalette[i] = reinterpret_cast<uint8 *>(&fPalette16[i]);
		}

		LineRenderer = &PretendoWindow::RenderLine16;
		break;

	case B_RGB32:
		for (int32 i = 0; i < 8; ++i) {
			fMappedPalette[i] = reinterpret_cast<uint8 *>(&fPalette32[i]);
		}

		LineRenderer = &PretendoWindow::RenderLine32;
		break;
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::SetFrontBuffer
//
// Configures the active video front buffer, prepares fullscreen/windowed
// buffer layout, and selects the appropriate scanline renderer.
//
// Recalculate the NES back-buffer scanline offsets whenever the
// active pixel format changes. This prevents stale RGB32 offsets
// when switching between windowed and fullscreen rendering.
//
// This supports switching between RGB32 windowed rendering and
// indexed-color fullscreen rendering without retaining stale offsets.
//
// Parameters:
//   bits        - Front-buffer base pointer.
//   cs          - Front-buffer color space.
//   pixel_width - Number of bytes per NES pixel in the back buffer.
//   row_bytes   - Number of bytes per front-buffer row.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::SetFrontBuffer (uint8 *bits, color_space cs, int32 pixel_width, int32 row_bytes)
{
	fFrontBuffer.bits = bits;
	fFrontBuffer.pixel_format = cs;
	fFrontBuffer.pixel_width = pixel_width;
	fFrontBuffer.row_bytes = row_bytes;

	// ---------------------------------------------------------------------
	// Always recalculate the NES back-buffer scanline offsets.
	//
	// Windowed RGB32 uses four bytes per pixel.
	// Fullscreen B_CMAP8 uses one byte per pixel.
	//
	// This prevents stale RGB32 offsets from being retained when
	// switching into fullscreen mode.
	// ---------------------------------------------------------------------

	for (int32 y = 0; y < screen_size::HEIGHT; ++y) {
		fLineOffsets[y] = fBackBuffer.bits + y * screen_size::WIDTH * pixel_width;
	}

	// ---------------------------------------------------------------------
	// Preserve the existing fullscreen framebuffer initialization.
	// ---------------------------------------------------------------------

	if (fFramework == video_framework::FULLSCREEN) {
		memset(fFrontBuffer.bits, 0x00, 480 * fFrontBuffer.row_bytes);
		memset(fDirtyBuffer.bits, 0xff, 480 * fFrontBuffer.row_bytes);

		fFrontBuffer.bits += (640 - screen_size::WIDTH * 2) / 2;
	}

	SetRenderer(cs);
}


// -----------------------------------------------------------------------------
// PretendoWindow::FinishExitFullScreen
//
// Finishes the transition back from fullscreen mode.  Controller input is
// cleared so fullscreen-polled keys do not stick.  The next windowed bitmap
// update is forced to repaint the full frame so stale fullscreen/windowed pixels
// do not remain visible.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::FinishExitFullScreen()
{
	fFullScreen = false;

	ClearControllerInput();

	ForceFullBitmapRedraw();
	ForceFullRedraw();

	snooze(50000);

	ForceFullBitmapRedraw();
	ForceFullRedraw();

	RestoreToolWindowsAfterFullScreen();

	InvalidateDebugViews();
}


// -----------------------------------------------------------------------------
// PretendoWindow::ChangeFramework
//
// Switches between video output frameworks, safely releases the previous
// framework, and configures the requested replacement.
//
// Fullscreen entry is prohibited during normal emulator Pause and
// debugger-controlled suspension.
//
// Debugger-stop suppression and execution-state validation are completed
// under the emulator mutex before committing the fullscreen transition.
//
// If fullscreen preparation fails, the current rendering framework
// remains unchanged.
//
// Fullscreen entry is asynchronous. VideoScreen::ScreenConnected() sends
// FULLSCREEN_READY after the display framebuffer becomes available.
//
// When leaving fullscreen, the emulator mutex protects the transition
// back to the windowed framebuffer. The old VideoScreen is destroyed only
// after the emulator can no longer render into its framebuffer.
//
// The emulator mutex is released before waiting for VideoScreen to quit,
// avoiding a potential lock-order deadlock between the two threads.
//
// Parameters:
//   fw - New video framework to activate.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::ChangeFramework (video_framework fw)
{
	// Reject overlapping framework transitions.
	if (fFrameworkChanging) {
		return;
	}

	// Nothing to do if the requested framework is already active.
	if (fFramework == fw) {
		return;
	}

	/*
	 * Prepare fullscreen entry before modifying the current
	 * rendering framework.
	 *
	 * The preparation function validates execution state and
	 * suppresses debugger stops under the emulator mutex.
	 *
	 * If preparation fails, leave the current rendering
	 * framework and debugger suspension state unchanged.
	 */
	if (fw == video_framework::FULLSCREEN) {
		if (!SuspendToolWindowsForFullScreen()) {
			return;
		}
	}

	const bool leavingFullScreen =
			fFramework == video_framework::FULLSCREEN;

	/*
	 * Fullscreen teardown must be synchronized with the emulator
	 * thread before any active framebuffer state is changed.
	 */
	if (leavingFullScreen) {
		if (!LockMutex()) {
			return;
		}
	}

	fFrameworkChanging = true;

	fPrevFramework = fFramework;
	fFramework = fw;

	fVideoMenu->ItemAt(fFramework)->SetMarked(true);

	/*
	 * Retain the old fullscreen window until its framebuffer is
	 * no longer referenced by the emulator.
	 */
	VideoScreen *oldVideoScreen = nullptr;

	/*
	 * Tear down the previous rendering framework.
	 */
	switch (fPrevFramework) {
		case video_framework::NONE:
			break;

		case video_framework::BITMAP:
			ClearBitmap(false);
			break;

		case video_framework::OVERLAY:
			ClearBitmap(true);

			if (fView) {
				fView->ClearViewOverlay();
				fView->SetViewColor(0, 0, 0);
				fView->Invalidate();
			}
			break;

		case video_framework::FULLSCREEN:
			ClearControllerInput();

			/*
			 * Disable fullscreen presentation before switching
			 * the framebuffer or releasing the emulator mutex.
			 */
			fFullScreen = false;

			oldVideoScreen = fVideoScreen;
			fVideoScreen = nullptr;
			break;
	}

	/*
	 * Configure the requested rendering framework.
	 */
	switch (fFramework) {
		case video_framework::NONE:
			fView->Invalidate();
			break;

		case video_framework::BITMAP:
			SetFrontBuffer(fBitmapBits, B_RGB32, 4,
					fBitmap->BytesPerRow());

			ClearBitmap(false);
			ClearDirty();

			ForceFullBitmapRedraw();
			break;

		case video_framework::OVERLAY:
		{
			rgb_color key;

			SetFrontBuffer(fOverlayBits, B_RGB16, 2,
					fOverlayBitmap->BytesPerRow());

			ClearBitmap(true);

			fView->SetViewOverlay(fOverlayBitmap,
					fOverlayBitmap->Bounds(),
					fView->Bounds(), &key, B_FOLLOW_ALL,
					B_OVERLAY_FILTER_HORIZONTAL
							| B_OVERLAY_FILTER_VERTICAL);

			fView->SetViewColor(key);
			fView->Invalidate();
			break;
		}

		case video_framework::FULLSCREEN:
			ClearControllerInput();

			fVideoScreen = new VideoScreen(this);
			fVideoScreen->Show();

			/*
			 * Fullscreen initialization completes asynchronously.
			 *
			 * Keep fFrameworkChanging set until the
			 * FULLSCREEN_READY handler configures the framebuffer.
			 */
			return;
	}

	/*
	 * The emulator now uses the replacement framebuffer.
	 *
	 * Release the emulator mutex before quitting VideoScreen,
	 * since Quit() can wait for the fullscreen window thread.
	 */
	if (leavingFullScreen) {
		UnlockMutex();
	}

	/*
	 * The old fullscreen framebuffer is no longer referenced by
	 * the active renderer, so its owning window can be destroyed.
	 */
	if (oldVideoScreen != nullptr) {
		if (oldVideoScreen->Lock()) {
			oldVideoScreen->Quit();
		}
	}

	/*
	 * Restore windowed presentation and debugger/tool-window
	 * state after leaving fullscreen.
	 */
	if (leavingFullScreen && fFramework != video_framework::FULLSCREEN) {
		FinishExitFullScreen();
	}

	fFrameworkChanging = false;
}


// -----------------------------------------------------------------------------
// PretendoWindow::DrawBitmap
//
// Copies the completed NES frame into the windowed display bitmap.
//
// Native 1x mode uses the MMX dirty blitter.
// Doubled 2x mode uses the MMX pixel-doubling and dirty blitter.
//
// The windowed source and destination use RGB32 pixels.
// The MMX size argument is a byte count, not a pixel count.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::DrawBitmap()
{
	if (fBitmap == nullptr || !fBitmap->IsValid() ||
			fBitmapBits == nullptr || fBackBuffer.bits == nullptr ||
			fDirtyBuffer.bits == nullptr) {
		return;
	}

	const int32 pixelWidth = fPixelWidth;

	// Verify that windowed rendering uses RGB32.
	if (pixelWidth != 4 || fBitmap->ColorSpace() != B_RGB32 || fBackBuffer.row_bytes != screen_size::WIDTH * 4) {
		fForceFullBitmapRedraw = true;
		return;
	}

	uint8 *dest = fBitmapBits;
	uint8 *source = fBackBuffer.bits;
	uint8 *dirty = fDirtyBuffer.bits;

	const size_t size = screen_size::WIDTH * pixelWidth;

	const int32 destRowBytes = fBitmap->BytesPerRow();
	const int32 sourceRowBytes = fBackBuffer.row_bytes;

	const bool fullRedraw = fForceFullBitmapRedraw;
	const bool doubled = fDoubled;

	// ---------------------------------------------------------------------
	// Process every visible NES scanline.
	// ---------------------------------------------------------------------

	for (int32 y = 0; y < screen_size::HEIGHT; ++y) {
		if (doubled) {
			// -------------------------------------------------------------
			// Force the MMX dirty comparison to detect every source block
			// when a complete bitmap redraw is required.
			// -------------------------------------------------------------

			if (fullRedraw) {
				for (size_t x = 0; x < size; ++x) {
					dirty[x] = source[x] ^ 0xff;
				}
			}

			// -------------------------------------------------------------
			// Double RGB32 pixels horizontally and vertically.
			//
			// size       = 1024 source bytes.
			// pixelWidth = 4 bytes per pixel.
			// -------------------------------------------------------------

			blit_2x_windowed_dirty_mmx(source, dirty, dest, size, pixelWidth, destRowBytes);
			dest += destRowBytes * 2;
		} else {
			if (fullRedraw) {
				// Copy the entire RGB32 scanline and synchronize
				// the dirty reference buffer.

				mmx_copy(dest, source, size);
				mmx_copy(dirty, source, size);
			} else {
				// Native-resolution RGB32 dirty blitting.

				blit_windowed_dirty_mmx(source, dirty, dest, size, pixelWidth);
			}

			dest += destRowBytes;
		}

		source += sourceRowBytes;
		dirty += sourceRowBytes;
	}

	fForceFullBitmapRedraw = false;

	PostMessage(messages::DRAW_BITMAP);
}


// -----------------------------------------------------------------------------
// PretendoWindow::DrawOverlay
//
// Reserved for future hardware-accelerated overlay rendering.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::DrawOverlay()
{
	// Overlay rendering is currently unsupported.
}


// -----------------------------------------------------------------------------
// PretendoWindow::DrawFullScreen
//
// Copies dirty NES back-buffer pixels to the fullscreen front buffer using the
// fullscreen 2x dirty blitter.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::DrawFullScreen()
{
	if (fFullScreen) {
		uint8 *dest = fFrontBuffer.bits;
		uint8 *source = fBackBuffer.bits;
		uint8 *dirty = fDirtyBuffer.bits;

		int32 const dx = fFrontBuffer.row_bytes;
		int32 const sx = fBackBuffer.row_bytes;

		for (int32 y = 0; y < screen_size::HEIGHT; y++) {
			blit_2x_dirty_mmx(dest, source, dirty, dx, screen_size::WIDTH);
			dest += (dx * 2);
			source += sx;
			dirty += sx;
		}
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::BlitScreen
//
// Dispatches the completed frame to the currently selected video framework,
// unless a framework change is in progress.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::BlitScreen()
{
	// decide which blitter to use based on the current video framework

	if (fFrameworkChanging) {
		return;
	}

	switch (fFramework) {
		case video_framework::NONE:
			break;

		case video_framework::BITMAP:
			DrawBitmap();
			break;

		case video_framework::OVERLAY:
			DrawOverlay();
			break;

		case video_framework::FULLSCREEN:
			DrawFullScreen();
			break;
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::RedrawLastFrame
//
// Redraws the most recently completed video frame while the emulator is paused.
// The main window is locked before touching its child view because this may be
// called from a debugger window thread.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::RedrawLastFrame()
{
	if (!Lock()) {
		return;
	}

	BView *child = ChildAt(0);

	if (child) {
		child->Invalidate();
		child->Window()->UpdateIfNeeded();
	}

	Unlock();
}


// -----------------------------------------------------------------------------
// PretendoWindow::ClearVideoView
//
// Clears the cached video frame and redraws the main emulator view black.  This
// prevents the previous ROM's final frame from remaining visible after a ROM is
// unloaded or replaced.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::ClearVideoView()
{
	if (fView) {
		fView->ClearLastFrame();
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::SubmitScanline
//
// Receives a completed scanline from the OS-neutral NES core and forwards it to
// the existing PretendoWindow scanline submission path.
//
// Parameters:
//   y      - Output scanline number in the range 0..239.
//   pixels - Pointer to the 256 rendered 32-bit pixels.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::SubmitScanline (int32_t y, const uint32_t *pixels)
{
	submit_scanline(y, pixels);
}


// -----------------------------------------------------------------------------
// PretendoWindow::submit_scanline
//
// Receives one rendered NES scanline and converts it into the emulator back
// buffer using the active scanline renderer.
//
// Parameters:
//   scanline - Scanline index to write.
//   source   - Source NES color-index scanline.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::submit_scanline (int scanline, const uint32_t *source)
{
	(this->*LineRenderer)(fLineOffsets[scanline], source);
}


// -----------------------------------------------------------------------------
// PretendoWindow::set_palette
//
// Builds mapped host palettes for 8-bit, 16-bit, 32-bit, and overlay output
// from the emulator RGB palette and color-emphasis table.
//
// Parameters:
//   intensity - Color-emphasis multiplier table.
//   pal       - Source RGB NES palette.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::set_palette (const color_emphasis_t *intensity, const rgb_color_t *pal)
{
	// ---------------------------------------------------------------------
	// Generate all eight NES color-emphasis palettes.
	//
	// The source palette contains 512 entries:
	//
	// Bits 0-5: NES color index (0-63).
	// Bits 6-8: Color-emphasis state (0-7).
	//
	// The NTSC waveform model has already applied the emphasis
	// effects, so no additional RGB multipliers are required.
	// ---------------------------------------------------------------------

	(void)intensity;

	int32 i, j;
	rgb_color c;

	for (i = 0; i < 8; ++i) {
		for (j = 0; j < 64; ++j) {
			c.red = pal[i * 64 + j].r;
			c.green = pal[i * 64 + j].g;
			c.blue = pal[i * 64 + j].b;

			// 8-bit indexed color.
			fPalette8[i][j] = BScreen().IndexForColor(c.red, c.green, c.blue);

			// 16-bit RGB565.
			fPalette16[i][j] = ((c.red & 0xf8) << 8);
			fPalette16[i][j] |= ((c.green & 0xfc) << 3);
			fPalette16[i][j] |= ((c.blue & 0xf8) >> 3);

			// 32-bit RGB.
			fPalette32[i][j] = (c.red << 16) | (c.green << 8) | (c.blue & 0xff);
		}
	}

	// ---------------------------------------------------------------------
	// Preserve the existing RGB565-to-YCbCr lookup tables.
	// These are used by the legacy overlay implementation.
	// ---------------------------------------------------------------------

	uint8 y;
	uint8 cb[65536];
	uint8 cr[65536];

	for (i = 0; i < 65536; ++i) {
		c.red = ((i & 0xf800) >> 11) << 3;
		c.green = ((i & 0x07e0) >> 5) << 2;
		c.blue = (i & 0x001f) << 3;

		y = fPaletteY[i] = (uint8)((int16)((double)
			(77.0 / 256.0) * (219 * (c.red / 256.0) + 16) +
			(150.0 / 256.0) * (219 * (c.green / 256.0) + 16) +
			(29.0 / 256.0) * (219 * (c.blue / 256.0) + 16)));

		cb[i] = (uint8)((int16)((double)
			(-44.0 / 256.0) * (219 * (c.red / 256.0) + 16) -
			(87.0 / 256.0) * (219 * (c.green / 256.0) + 16) +
			(131.0 / 256.0) * (219 * (c.blue / 256.0) + 16) + 128.0));

		cr[i] = (uint8)((int16)((double)
			(131.0 / 256.0) * (219 * (c.red / 256.0) + 16) -
			(110.0 / 256.0) * (219 * (c.green / 256.0) + 16) -
			(21.0 / 256.0) * (219 * (c.blue / 256.0) + 16) + 128.0));

		fPaletteYCbCr[i] = (cr[i] << 24) | (0 << 16) | (cb[i] << 8) | (y & 0xff);
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::start_frame
//
// Prepares per-frame video state before the emulator renders a frame.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::start_frame()
{
	fPixelWidth = fFrontBuffer.pixel_width;
	fBackBuffer.row_bytes = screen_size::WIDTH * fPixelWidth;
}


// -----------------------------------------------------------------------------
// PretendoWindow::ClearAudioStaging
//
// Discards any partially accumulated host audio block.
//
// This is used when stopping, starting, or resetting emulation so samples from
// two different emulator timelines cannot be combined into one host audio
// block.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::ClearAudioStaging()
{
	fHostAudioBufferCount = 0;
}


// -----------------------------------------------------------------------------
// PretendoWindow::end_frame
//
// Presents the completed video frame and transfers generated APU samples into
// fixed-size host audio blocks.
//
// Samples are accumulated across normal video-frame boundaries because the
// fractional APU sample scheduler does not necessarily generate exactly one
// complete host block per video frame.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::end_frame()
{
	/*
	 * Present the completed video frame first.
	 */
	BlitScreen();

	/*
	 * Accumulate only samples actually generated by the APU.
	 */
	while (true) {
		const size_t space = kHostAudioBlockSize - fHostAudioBufferCount;
		const size_t count = nes::apu::read_samples(fHostAudioBuffer + fHostAudioBufferCount, space);

		fHostAudioBufferCount += count;

		if (fHostAudioBufferCount == kHostAudioBlockSize) {
			fAudioStream->Stream(fHostAudioBuffer, kHostAudioBlockSize);

			fHostAudioBufferCount = 0;
			continue;
		}

		if (count < space) {
			break;
		}
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::emulator_thread
//
// Main emulator worker thread.
//
// Executes NES frames while normal emulation is running. When a CPU debugger
// breakpoint interrupts a frame, the incomplete frame is not presented, and
// normal execution is suspended until the debugger explicitly resumes it.
//
// The emulator mutex is released before waiting in the debugger-paused state,
// allowing debugger windows to inspect CPU, PPU, APU, and mapper state.
//
// Parameters:
//   data - Pointer to the owning PretendoWindow.
//
// Returns:
//   B_OK when the worker thread exits.
// -----------------------------------------------------------------------------
status_t
PretendoWindow::emulator_thread (void *data)
{
	PretendoWindow *window = reinterpret_cast<PretendoWindow *>(data);

	while (true) {

		/*
		 * When emulation is stopped, do not compete with the main window
		 * for the emulator mutex.
		 */
		if (!window->fRunning) {
			snooze(1000);

			if (!window->fMutex) {
				break;
			}

			continue;
		}

		/*
		 * Acquire exclusive access to the emulation core before executing
		 * the next portion of the NES frame.
		 */
		if (!window->LockMutex()) {
			break;
		}

		if (!nes::ppu::system_paused) {
			window->start_frame();
			/*
			 * run_frame() returns false if an execution breakpoint,
			 * memory watchpoint, or other debugger stop interrupts
			 * execution before the frame finishes.
			 */
			const bool frameCompleted = nes::run_frame(window);

			if (frameCompleted) {
				/*
				 * Only present video and transfer audio after an
				 * entire frame has completed.
				 */
				window->end_frame();

				if (window->ShouldPollGlobalInput()) {
					window->ReadKeyStates();
				}

			} else if (nes::cpu::debug_breakpoint_hit()) {
				/*
				 * The CPU has stopped at a debugger condition.
				 *
				 * Suspend normal PPU execution so the worker does not
				 * repeatedly attempt the same interrupted CPU cycle.
				 *
				 * Mute debugger audio and discard partially accumulated
				 * host audio samples so suspended emulation does not
				 * produce stale or incomplete audio output.
				 *

				 * Leave the CPU breakpoint latch intact. It will be
				 * cleared by DebugResumeExecution().
				 */
				window->fDebuggerPausedEmulation = true;
				nes::ppu::system_paused = true;

				window->MuteAudioForDebugging();
				window->ClearAudioStaging();
			}
		}

		/*
		 * Always release the mutex, including when a debugger
		 * breakpoint has interrupted execution.
		 */
		window->UnlockMutex();

		/*
		 * Avoid spinning while the debugger owns the paused state.
		 * The GUI remains free to receive keyboard and mouse events.
		 */
		if (nes::ppu::system_paused) {
			snooze(10000);
		}
	}

	return B_OK;
}


// -----------------------------------------------------------------------------
// PretendoWindow::CheckKey
//
// Updates one NES controller button from Haiku's global key state table.  This
// is used only while fullscreen mode is active, where normal BView key events
// may not be delivered reliably.
//
// Parameters:
//   index - NES controller button index.
//   key   - Haiku key code to test.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
inline void
PretendoWindow::CheckKey (int32 index, int32 key)
{
	nes::input::controller1.keystate_[index] = fKeyStates.key_states[key >> 3] & (1 << (7 - (key % 8)));
}


// -----------------------------------------------------------------------------
// PretendoWindow::ReadKeyStates
//
// Polls global keyboard state and maps configured keys to NES controller input.
// This is intentionally used only in fullscreen mode so debugger/tool-window
// shortcuts do not also trigger emulator controller buttons.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
inline void
PretendoWindow::ReadKeyStates()
{
	get_key_info(&fKeyStates);

	CheckKey(Controller::INDEX_UP, 		fUpKey);
	CheckKey(Controller::INDEX_DOWN, 	fDownKey);
	CheckKey(Controller::INDEX_LEFT, 	fLeftKey);
	CheckKey(Controller::INDEX_RIGHT, 	fRightKey);
	CheckKey(Controller::INDEX_SELECT,	fSelectKey);
	CheckKey(Controller::INDEX_START, 	fStartKey);
	CheckKey(Controller::INDEX_B, 		fBKey);
	CheckKey(Controller::INDEX_A, 		fAKey);
}


// -----------------------------------------------------------------------------
// PretendoWindow::HandleEmulatorKey
//
// Updates controller-1 input state from a focused PretendoView key event.  This
// is the normal windowed-mode input path and prevents debugger/tool-window
// shortcuts from also affecting emulator input.
//
// Parameters:
//   key     - Haiku key code.
//   pressed - true on key down, false on key up.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::HandleEmulatorKey (int32 key, bool pressed)
{
	const uint8 value = pressed ? 1 : 0;

	if (key == fUpKey) {
		nes::input::controller1.keystate_[Controller::INDEX_UP] = value;
	} else if (key == fDownKey) {
		nes::input::controller1.keystate_[Controller::INDEX_DOWN] = value;
	} else if (key == fLeftKey) {
		nes::input::controller1.keystate_[Controller::INDEX_LEFT] = value;
	} else if (key == fRightKey) {
		nes::input::controller1.keystate_[Controller::INDEX_RIGHT] = value;
	} else if (key == fSelectKey) {
		nes::input::controller1.keystate_[Controller::INDEX_SELECT] = value;
	} else if (key == fStartKey) {
		nes::input::controller1.keystate_[Controller::INDEX_START] = value;
	} else if (key == fBKey) {
		nes::input::controller1.keystate_[Controller::INDEX_B] = value;
	} else if (key == fAKey) {
		nes::input::controller1.keystate_[Controller::INDEX_A] = value;
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::ClearControllerInput
//
// Releases all controller-1 buttons.  This prevents stuck buttons when changing
// focus, entering debugger step mode, or switching between windowed and
// fullscreen input paths.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::ClearControllerInput()
{
	nes::input::controller1.keystate_[Controller::INDEX_UP] = 0;
	nes::input::controller1.keystate_[Controller::INDEX_DOWN] = 0;
	nes::input::controller1.keystate_[Controller::INDEX_LEFT] = 0;
	nes::input::controller1.keystate_[Controller::INDEX_RIGHT] = 0;
	nes::input::controller1.keystate_[Controller::INDEX_SELECT] = 0;
	nes::input::controller1.keystate_[Controller::INDEX_START] = 0;
	nes::input::controller1.keystate_[Controller::INDEX_B] = 0;
	nes::input::controller1.keystate_[Controller::INDEX_A] = 0;
}


// -----------------------------------------------------------------------------
// PretendoWindow::BeginToolInput
//
// Marks that a debugger/tool window owns keyboard input.  While at least one
// tool window is active, fullscreen global keyboard polling is disabled so tool
// shortcuts cannot leak into NES controller input.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::BeginToolInput()
{
	fToolInputDepth++;

	ClearControllerInput();
}


// -----------------------------------------------------------------------------
// PretendoWindow::EndToolInput
//
// Releases one debugger/tool-window keyboard ownership claim.  The counter is
// clamped at zero so duplicate close/destruction paths cannot make it negative.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::EndToolInput()
{
	if (fToolInputDepth > 0) {
		fToolInputDepth--;
	} else {
		fToolInputDepth = 0;
	}

	if (fToolInputDepth == 0) {
		ClearControllerInput();
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::ResetToolInput
//
// Clears all debugger/tool keyboard ownership state and releases controller
// input.  Use this only when all tool windows have also been closed or
// invalidated, because it discards the open-window counter.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::ResetToolInput()
{
	fToolInputDepth = 0;

	ClearControllerInput();
}


// -----------------------------------------------------------------------------
// PretendoWindow::ToolInputActive
//
// Returns whether any debugger/tool window currently owns keyboard input.
//
// Parameters:
//   None.
//
// Returns:
//   true if one or more tool windows own keyboard input.
// -----------------------------------------------------------------------------
bool
PretendoWindow::ToolInputActive() const
{
	return fToolInputDepth > 0;
}


// -----------------------------------------------------------------------------
// PretendoWindow::ShouldPollGlobalInput
//
// Returns whether global keyboard polling should be used for emulator input.
// Global polling is needed in fullscreen mode, but it is disabled whenever a
// debugger/tool window owns keyboard input or the emulator is debugger-paused.
//
// Parameters:
//   None.
//
// Returns:
//   true if fullscreen global input polling should be active.
// -----------------------------------------------------------------------------
bool
PretendoWindow::ShouldPollGlobalInput() const
{
	if (!fFullScreen) {
		return false;
	}

	if (ToolInputActive()) {
		return false;
	}

	if (nes::ppu::system_paused) {
		return false;
	}

	return true;
}


// -----------------------------------------------------------------------------
// PretendoWindow::CountVisibleToolWindows
//
// Counts the debugger and utility windows that currently exist and are visible.
//
// Each window is locked before its hidden state is inspected.  Missing windows
// and windows that cannot be locked are ignored.  The resulting count is used
// to rebuild tool-input ownership after fullscreen tool windows are restored.
//
// Parameters:
//   None.
//
// Returns:
//   Number of currently visible debugger and utility windows.
// -----------------------------------------------------------------------------
int32
PretendoWindow::CountVisibleToolWindows() const
{
	int32 count = 0;

	auto countWindow = [&count](BWindow *window)
	{
		if (!window) {
			return;
		}

		if (!window->Lock()) {
			return;
		}

		if (!window->IsHidden()) {
			count++;
		}

		window->Unlock();
	};

	countWindow(fROMInfoWindow);
	countWindow(fPaletteWindow);
	countWindow(fInputWindow);

	countWindow(fPatternTable1Window);
	countWindow(fPatternTable2Window);

	countWindow(fNameTable1Window);
	countWindow(fNameTable2Window);
	countWindow(fNameTable3Window);
	countWindow(fNameTable4Window);

	countWindow(fPaletteDebugWindow);
	countWindow(fOAMDebugWindow);

	countWindow(fPPUStatusWindow);
	countWindow(fPPUWriteLogWindow);
	countWindow(fPPUMemoryWindow);

	countWindow(fCPUStatusWindow);
	countWindow(fCPUDisasmWindow);
	countWindow(fCPUMemoryWindow);
	countWindow(fCPUTraceWindow);
	countWindow(fZeroPageWindow);
	countWindow(fStackWindow);
	countWindow(fBreakPointWindow);

	countWindow(fAPUStatusWindow);
	countWindow(fAPUWriteLogWindow);
	countWindow(fAPUExplorerWindow);
	countWindow(fAPUScopeWindow);
	countWindow(fAPUFrameSequencerWindow);

	countWindow(fMapperExplorerWindow);

	return count;
}


// -----------------------------------------------------------------------------
// PretendoWindow::ShowToolWindowAfterFullScreen
//
// Restores a debugger or utility window after leaving fullscreen mode when that
// window had been visible before fullscreen was entered.
//
// The window is left unchanged when it was previously hidden.  Otherwise, it is
// locked and shown only if it is currently hidden.
//
// Parameters:
//   window     - Tool or debugger window to restore.
//   wasVisible - true if the window was visible before entering fullscreen.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::ShowToolWindowAfterFullScreen (BWindow *window, bool wasVisible)
{
	if (!window || !wasVisible) {
		return;
	}

	if (!window->Lock()) {
		return;
	}

	if (window->IsHidden()) {
		window->Show();
	}

	window->Unlock();
}


// -----------------------------------------------------------------------------
// PretendoWindow::HideToolWindowForFullScreen
//
// Hides a debugger or utility window before entering fullscreen mode and reports
// whether the window had been visible.
//
// The window is locked before its visibility state is inspected.  Visible
// windows are hidden, while windows that are already hidden are left unchanged.
// The previous visibility state is returned so it can later be restored.
//
// Parameters:
//   window - Tool or debugger window to inspect and optionally hide.
//
// Returns:
//   true if the window was visible before being hidden, false otherwise.
// -----------------------------------------------------------------------------
bool
PretendoWindow::HideToolWindowForFullScreen (BWindow *window)
{
	if (!window) {
		return false;
	}

	if (!window->Lock()) {
		return false;
	}

	const bool wasVisible = !window->IsHidden();

	if (wasVisible) {
		window->Hide();
	}

	window->Unlock();

	return wasVisible;
}


// -----------------------------------------------------------------------------
// PretendoWindow::SuspendToolWindowsForFullScreen
//
// Prepares debugger and tool-window suspension for fullscreen entry.
//
// Acquires the emulator mutex and verifies that normal execution has
// not been interrupted by a debugger stop since fullscreen entry was
// requested.
//
// Global CPU debugger stops are suppressed while the emulator mutex
// remains held, preventing a BreakPoint or watchpoint from occurring
// between execution-state validation and debugger-stop suppression.
//
// Configured BreakPoints, watchpoints, stack BreakPoints, and accumulated
// hit counters are preserved.
//
// The emulator mutex is released before hiding tool windows to avoid
// introducing window-looper and emulator-mutex lock-order dependencies.
//
// If preparation fails, the existing execution and tool-window states
// remain unchanged.
//
// Parameters:
//   None.
//
// Returns:
//   true if fullscreen tool-window suspension was successfully prepared;
//   false if fullscreen entry must be rejected.
// -----------------------------------------------------------------------------
bool
PretendoWindow::SuspendToolWindowsForFullScreen()
{
	if (fToolWindowsSuspendedForFullScreen) {
		return false;
	}

	/*
	 * Stopped emulation and normal pause retain the emulator
	 * mutex. Do not attempt to reacquire it in either state.
	 */
	if (!fRunning || fPaused) {
		return false;
	}

	if (!LockMutex(2000000)) {
		std::cerr << "SuspendToolWindowsForFullScreen: timed out waiting for emulator mutex." << std::endl;
		return false;
	}

	/*
	 * Recheck execution state while the emulator worker thread
	 * cannot advance the emulation core.
	 *
	 * A debugger stop may have occurred after fullscreen entry
	 * was requested but before the mutex was acquired.
	 */
	if (!fRunning || IsEmulatorPaused() || nes::ppu::system_paused) {
		UnlockMutex();
		return false;
	}

	/*
	 * Establish fullscreen debugger-stop suppression before
	 * allowing the emulator worker thread to continue.
	 */
	fToolWindowsSuspendedForFullScreen = true;

	if (nes::cpu::debug_breaks_enabled()) {
		nes::cpu::debug_set_breaks_enabled(false);
	}

	UnlockMutex();

	// -------------------------------------------------------------------------
	// General tools
	// -------------------------------------------------------------------------

	fWasROMInfoWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fROMInfoWindow);
	fWasPaletteWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fPaletteWindow);
	fWasInputWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fInputWindow);

	// -------------------------------------------------------------------------
	// Pattern Tables
	// -------------------------------------------------------------------------

	fWasPatternTable1WindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fPatternTable1Window);
	fWasPatternTable2WindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fPatternTable2Window);

	// -------------------------------------------------------------------------
	// Name Tables
	// -------------------------------------------------------------------------

	fWasNameTable1WindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fNameTable1Window);
	fWasNameTable2WindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fNameTable2Window);
	fWasNameTable3WindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fNameTable3Window);
	fWasNameTable4WindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fNameTable4Window);

	// -------------------------------------------------------------------------
	// Graphics debuggers
	// -------------------------------------------------------------------------

	fWasPaletteDebugWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fPaletteDebugWindow);
	fWasOAMDebugWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fOAMDebugWindow);


	// -------------------------------------------------------------------------
	// PPU tools
	// -------------------------------------------------------------------------

	fWasPPUStatusWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fPPUStatusWindow);
	fWasPPUWriteLogWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fPPUWriteLogWindow);
	fWasPPUMemoryWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fPPUMemoryWindow);

	// -------------------------------------------------------------------------
	// CPU tools
	// -------------------------------------------------------------------------

	fWasCPUStatusWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fCPUStatusWindow);
	fWasCPUDisasmWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fCPUDisasmWindow);
	fWasCPUMemoryWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fCPUMemoryWindow);
	fWasCPUTraceWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fCPUTraceWindow);
	fWasZeroPageWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fZeroPageWindow);
	fWasStackWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fStackWindow);
	fWasBreakPointWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fBreakPointWindow);

	// -------------------------------------------------------------------------
	// APU tools
	// -------------------------------------------------------------------------

	fWasAPUStatusWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fAPUStatusWindow);
	fWasAPUWriteLogWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fAPUWriteLogWindow);
	fWasAPUExplorerWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fAPUExplorerWindow);
	fWasAPUScopeWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fAPUScopeWindow);
	fWasAPUFrameSequencerWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fAPUFrameSequencerWindow);

	// -------------------------------------------------------------------------
	// Other tools
	// -------------------------------------------------------------------------

	fWasMapperExplorerWindowVisibleBeforeFullScreen = HideToolWindowForFullScreen(fMapperExplorerWindow);


	// No tool window owns fullscreen keyboard input while suspended.
	fToolInputDepth = 0;

	ClearControllerInput();

	return true;

}


// -----------------------------------------------------------------------------
// PretendoWindow::RestoreToolWindowsAfterFullScreen
//
//
// Global CPU debugger activation is restored after fullscreen tool-window
// suspension ends. Debugger stops are re-enabled only when at least one
// execution-related debugger window remains open.
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::RestoreToolWindowsAfterFullScreen()
{
	if (!fToolWindowsSuspendedForFullScreen) {
		return;
	}

	// -------------------------------------------------------------------------
	// General tools
	// -------------------------------------------------------------------------

	ShowToolWindowAfterFullScreen(fROMInfoWindow, fWasROMInfoWindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fPaletteWindow, fWasPaletteWindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fInputWindow, fWasInputWindowVisibleBeforeFullScreen);

	// -------------------------------------------------------------------------
	// Pattern Tables
	// -------------------------------------------------------------------------

	ShowToolWindowAfterFullScreen(fPatternTable1Window, fWasPatternTable1WindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fPatternTable2Window, fWasPatternTable2WindowVisibleBeforeFullScreen);

	// -------------------------------------------------------------------------
	// Name Tables
	// -------------------------------------------------------------------------

	ShowToolWindowAfterFullScreen(fNameTable1Window, fWasNameTable1WindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fNameTable2Window, fWasNameTable2WindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fNameTable3Window, fWasNameTable3WindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fNameTable4Window, fWasNameTable4WindowVisibleBeforeFullScreen);

	// -------------------------------------------------------------------------
	// Graphics debuggers
	// -------------------------------------------------------------------------

	ShowToolWindowAfterFullScreen(fPaletteDebugWindow, fWasPaletteDebugWindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fOAMDebugWindow, fWasOAMDebugWindowVisibleBeforeFullScreen);

	// -------------------------------------------------------------------------
	// PPU tools
	// -------------------------------------------------------------------------

	ShowToolWindowAfterFullScreen(fPPUStatusWindow, fWasPPUStatusWindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fPPUWriteLogWindow, fWasPPUWriteLogWindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fPPUMemoryWindow, fWasPPUMemoryWindowVisibleBeforeFullScreen);

	// -------------------------------------------------------------------------
	// CPU tools
	// -------------------------------------------------------------------------

	ShowToolWindowAfterFullScreen(fCPUStatusWindow, fWasCPUStatusWindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fCPUDisasmWindow, fWasCPUDisasmWindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fCPUMemoryWindow, fWasCPUMemoryWindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fCPUTraceWindow, fWasCPUTraceWindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fZeroPageWindow, fWasZeroPageWindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fStackWindow, fWasStackWindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fBreakPointWindow, fWasBreakPointWindowVisibleBeforeFullScreen);

	// -------------------------------------------------------------------------
	// APU tools
	// -------------------------------------------------------------------------

	ShowToolWindowAfterFullScreen(fAPUStatusWindow, fWasAPUStatusWindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fAPUWriteLogWindow, fWasAPUWriteLogWindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fAPUExplorerWindow, fWasAPUExplorerWindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fAPUScopeWindow, fWasAPUScopeWindowVisibleBeforeFullScreen);
	ShowToolWindowAfterFullScreen(fAPUFrameSequencerWindow, fWasAPUFrameSequencerWindowVisibleBeforeFullScreen);

	// -------------------------------------------------------------------------
	// Other tools
	// -------------------------------------------------------------------------

	ShowToolWindowAfterFullScreen(fMapperExplorerWindow, fWasMapperExplorerWindowVisibleBeforeFullScreen);

	// Rebuild ownership from the windows that actually survived fullscreen.
	fToolInputDepth = CountVisibleToolWindows();


	// -------------------------------------------------------------------------
	// Clear saved general-tool visibility
	// -------------------------------------------------------------------------

	fWasROMInfoWindowVisibleBeforeFullScreen = false;
	fWasPaletteWindowVisibleBeforeFullScreen = false;
	fWasInputWindowVisibleBeforeFullScreen = false;

	// -------------------------------------------------------------------------
	// Clear saved Pattern Table visibility
	// -------------------------------------------------------------------------

	fWasPatternTable1WindowVisibleBeforeFullScreen = false;
	fWasPatternTable2WindowVisibleBeforeFullScreen = false;

	// -------------------------------------------------------------------------
	// Clear saved Name Table visibility
	// -------------------------------------------------------------------------

	fWasNameTable1WindowVisibleBeforeFullScreen = false;
	fWasNameTable2WindowVisibleBeforeFullScreen = false;
	fWasNameTable3WindowVisibleBeforeFullScreen = false;
	fWasNameTable4WindowVisibleBeforeFullScreen = false;

	// -------------------------------------------------------------------------
	// Clear saved graphics-debugger visibility
	// -------------------------------------------------------------------------

	fWasPaletteDebugWindowVisibleBeforeFullScreen = false;
	fWasOAMDebugWindowVisibleBeforeFullScreen = false;

	// -------------------------------------------------------------------------
	// Clear saved PPU-tool visibility
	// -------------------------------------------------------------------------

	fWasPPUStatusWindowVisibleBeforeFullScreen = false;
	fWasPPUWriteLogWindowVisibleBeforeFullScreen = false;
	fWasPPUMemoryWindowVisibleBeforeFullScreen = false;

	// -------------------------------------------------------------------------
	// Clear saved CPU-tool visibility
	// -------------------------------------------------------------------------

	fWasCPUStatusWindowVisibleBeforeFullScreen = false;
	fWasCPUDisasmWindowVisibleBeforeFullScreen = false;
	fWasCPUMemoryWindowVisibleBeforeFullScreen = false;
	fWasCPUTraceWindowVisibleBeforeFullScreen = false;
	fWasZeroPageWindowVisibleBeforeFullScreen = false;
	fWasStackWindowVisibleBeforeFullScreen = false;
	fWasBreakPointWindowVisibleBeforeFullScreen = false;

	// -------------------------------------------------------------------------
	// Clear saved APU-tool visibility
	// -------------------------------------------------------------------------

	fWasAPUStatusWindowVisibleBeforeFullScreen = false;
	fWasAPUWriteLogWindowVisibleBeforeFullScreen = false;
	fWasAPUExplorerWindowVisibleBeforeFullScreen = false;
	fWasAPUScopeWindowVisibleBeforeFullScreen = false;
	fWasAPUFrameSequencerWindowVisibleBeforeFullScreen = false;

	// -------------------------------------------------------------------------
	// Clear saved Other Tool visibility
	// -------------------------------------------------------------------------

	fWasMapperExplorerWindowVisibleBeforeFullScreen = false;


	fToolWindowsSuspendedForFullScreen = false;

	ClearControllerInput();

	/*
	 * Restore the global CPU debugger-stop policy after the debugger
	 * windows and their tool-input ownership have been restored.
	 */
	UpdateDebuggerActivation();

	InvalidateDebugViews();
}


// -----------------------------------------------------------------------------
// PretendoWindow::ConnectDebugViews
//
// Reconnects open name table windows to the currently open pattern table
// windows so cross-window highlighting remains valid.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::ConnectDebugViews()
{
	if (fNameTable1Window) {
		if (fNameTable1Window->Lock()) {
			fNameTable1Window->SetPatternTables(fPatternTable1Window, fPatternTable2Window);
			fNameTable1Window->Unlock();
		}
	}

	if (fNameTable2Window && fNameTable2Window->Lock()) {
		fNameTable2Window->SetPatternTables(fPatternTable1Window, fPatternTable2Window);
		fNameTable2Window->Unlock();
	}

	if (fNameTable3Window && fNameTable3Window->Lock()) {
		fNameTable3Window->SetPatternTables(fPatternTable1Window, fPatternTable2Window);
		fNameTable3Window->Unlock();
	}

	if (fNameTable4Window && fNameTable4Window->Lock()) {
		fNameTable4Window->SetPatternTables(fPatternTable1Window, fPatternTable2Window);
		fNameTable4Window->Unlock();
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::MuteAudioForDebugging
//
// Mutes emulator audio while execution is under debugger control.
//
// Debugger-level APU muting is enabled, and the host audio stream is muted,
// cleared, and repaced so no stale or partially buffered samples are emitted
// while the emulator is paused or stepped by the debugger.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::MuteAudioForDebugging()
{
	nes::apu::debug_set_audio_muted(true);

	if (fAudioStream) {
		fAudioStream->SetMuted(true);
		fAudioStream->ClearBuffer();
		fAudioStream->ResetPacing();
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::ResumeAudioAfterDebugging
//
// Restores normal audio output after debugger-controlled execution.
//
// Debugger-level APU muting is disabled, and the host audio stream is cleared,
// repaced, and unmuted so stale buffered samples do not produce clicks or resume
// from an outdated audio position.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::ResumeAudioAfterDebugging()
{
	nes::apu::debug_set_audio_muted(false);

	if (fAudioStream) {
		fAudioStream->ClearBuffer();
		fAudioStream->ResetPacing();
		fAudioStream->SetMuted(false);
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::StartEmulatorForRunning
//
// Initializes a stopped emulator session for normal execution.
//
// Resets the emulation core, clears any latched debugger stop, restores
// normal audio output, and clears controller input.
//
// Once initialization is complete, mark emulation as running, synchronize
// fullscreen menu availability, and release the retained emulator mutex.
//
// Notify the CPU disassembly view after releasing the mutex so it can
// discard any frozen snapshot and resume following the live CPU PC.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::StartEmulatorForRunning()
{
	if (fRunning) {
		return;
	}

	if (!nes::cart.mapper()) {
		return;
	}

	reset(nes::reset_type::hard);

	nes::cpu::debug_clear_breakpoint_hit();
	nes::apu::debug_set_audio_muted(false);
	nes::ppu::system_paused = false;

	ClearControllerInput();

	if (fAudioStream) {
		fAudioStream->ClearBuffer();
		fAudioStream->ResetPacing();
		fAudioStream->SetMuted(false);
		fAudioStream->Start();
	}

	fDebuggerPausedEmulation = false;
	fPaused = false;
	fRunning = true;

	UpdateFullscreenMenuAvailability();

	fMutex->Unlock();

	NotifyCPUDisasmExecutionComplete();
}


// -----------------------------------------------------------------------------
// PretendoWindow::EnsureDebugSessionStarted
//
// Initializes a debugger-controlled emulation session if a ROM is
// loaded but emulation has not yet started.
//
// The emulator mutex is already retained while stopped. Initialize
// the emulation core, establish debugger-controlled suspension,
// synchronize fullscreen menu availability, and release the mutex
// so debugger operations can acquire it.
//
// Normal pause and debugger pause are tracked independently.
// Fullscreen entry remains prohibited during debugger suspension.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::EnsureDebugSessionStarted()
{
	if (fRunning || !nes::cart.mapper()) {
		return;
	}

	reset(nes::reset_type::hard);

	nes::cpu::debug_clear_breakpoint_hit();
	nes::ppu::system_paused = true;

	MuteAudioForDebugging();
	ClearControllerInput();
	ClearAudioStaging();

	if (fAudioStream) {
		fAudioStream->Start();
	}

	fPaused = false;
	fDebuggerPausedEmulation = true;
	fRunning = true;

	fEmuMenu->ItemAt(1)->SetMarked(false);

	UpdateFullscreenMenuAvailability();

	UnlockMutex();
}


// -----------------------------------------------------------------------------
// PretendoWindow::PrepareDebuggerExecution
//
// Prepares the emulator for debugger-controlled execution.
//
// If emulation is stopped, initialize a debugger session. If emulation
// is normally paused, transfer the retained emulator mutex to the
// debugger operation and establish debugger-controlled suspension.
//
// If emulation is running normally, acquire the emulator mutex before
// establishing debugger-controlled suspension.
//
// Fullscreen menu availability is synchronized after establishing
// debugger suspension in either execution path.
//
// On success, the emulator mutex is acquired and must be released
// by the caller after completing the debugger operation.
//
// This function must execute on the main window's looper thread.
//
// Parameters:
//   None.
//
// Returns:
//   true if the emulator is ready and the mutex has been acquired.
// -----------------------------------------------------------------------------
bool
PretendoWindow::PrepareDebuggerExecution()
{
	if (!nes::cart.mapper()) {
		return false;
	}

	EnsureDebugSessionStarted();

	if (!fRunning) {
		return false;
	}

	if (fPaused) {
		/*
		 * The normal pause already holds the emulator mutex.
		 * Transfer that retained lock to the debugger operation.
		 */
		nes::ppu::system_paused = true;
		fDebuggerPausedEmulation = true;

		MuteAudioForDebugging();
		ClearControllerInput();

		fPaused = false;

		fEmuMenu->ItemAt(1)->SetMarked(false);

		if (fAudioStream) {
			fAudioStream->Start();
		}

		UpdateFullscreenMenuAvailability();

		return true;
	}

	if (!LockMutex(2000000)) {
		std::cerr << "PrepareDebuggerExecution: timed out waiting for emulator mutex." << std::endl;
		return false;
	}

	nes::ppu::system_paused = true;
	fDebuggerPausedEmulation = true;

	MuteAudioForDebugging();
	ClearControllerInput();

	UpdateFullscreenMenuAvailability();

	return true;
}


// -----------------------------------------------------------------------------
// PretendoWindow::NotifyCPUDisasmExecutionComplete
//
// Notifies the CPU disassembly view that a debugger execution command
// has completed.
//
// The notification is dispatched asynchronously so the disassembly view
// can update its program counter context on its own window thread.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::NotifyCPUDisasmExecutionComplete()
{
	if (!fCPUDisasmWindow) {
		return;
	}

	if (!fCPUDisasmWindow->Lock()) {
		return;
	}

	BView *child = fCPUDisasmWindow->ChildAt(0);
	CPUDisasmView *view = dynamic_cast<CPUDisasmView *>(child);

	if (view) {
		fCPUDisasmWindow->PostMessage(kCPUDisasmExecutionComplete, view);
	}

	fCPUDisasmWindow->Unlock();
}


// -----------------------------------------------------------------------------
// PretendoWindow::DebugStepInstruction
//
// Executes one CPU instruction under debugger control.
//
// Requests originating from another window thread are dispatched to the main
// window's looper. The debugger execution state is then prepared and the
// emulator mutex acquired before the instruction is executed.
//
// Prepare the CPU for explicit single-instruction stepping. Existing latched
// debugger stops are released using the CPU's reason-aware resume mechanism.
//
// When no debugger stop is latched, suppress BreakPoint checks once at the
// current instruction boundary so an enabled execute BreakPoint does not
// require an additional step command before the instruction can execute.
//
// Memory READ/WRITE watchpoints remain active during instruction execution.
//
// After execution, the emulator mutex is released before refreshing the
// video output and debugger views.
//
// The CPU disassembly view receives an asynchronous completion notification
// so it can update its instruction context on its own window thread.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::DebugStepInstruction()
{
	if (find_thread(nullptr) != Thread()) {
		PostMessage(messages::DEBUG_STEP_INSTRUCTION);
		return;
	}

	if (!PrepareDebuggerExecution()) {
		return;
	}

	nes::cpu::debug_prepare_instruction_step();

	nes::debug_step_instruction();

	UnlockMutex();

	RedrawLastFrame();
	InvalidateDebugViews();
	NotifyCPUDisasmExecutionComplete();
}


// -----------------------------------------------------------------------------
// PretendoWindow::LoadROMPath
//
// Loads a ROM from a filesystem path using the shared ROM-loading routine.
//
// The previous cartridge is stopped and released before loading the new ROM.
// Once the cartridge has been loaded successfully, the NES subsystems are
// reset, video buffers are refreshed, controller and audio state are cleared,
// and debugger windows are synchronized with the new cartridge.
//
// The newly loaded cartridge remains stopped.  The emulator mutex remains
// retained until execution is explicitly started through Run or a debugger
// execution command.
//
// Keeping the cartridge stopped allows debugger inspection and breakpoint
// configuration before normal CPU execution begins.
//
// This routine is shared by menu-based ROM loading, recent-document
// loading, and drag-and-drop loading.
//
// Parameters:
//   path - Filesystem path to the ROM image.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::LoadROMPath (const char *path)
{
	if (!path) {
		return;
	}

	// Release the previously loaded cartridge and its display state.
	OnFreeROM();

	// Load the new cartridge exactly once.
	if (nes::cart.load(path) == false) {
		(new BAlert("Error", "Error. Couldn't load ROM Image.", "Okay",
			nullptr, nullptr, B_WIDTH_AS_USUAL, B_STOP_ALERT))->Go();

		return;
	}

	// Perform a single hard reset after the new mapper has been installed.
	nes::reset(nes::reset_type::hard);

	// Force the new ROM's first frame to redraw the complete bitmap.
	ForceFullBitmapRedraw();

	// Clear any input state left by the previous cartridge.
	ClearControllerInput();

	/*
	 * Clear debugger suspension and audio muting state in preparation
	 * for subsequent execution.  The newly loaded cartridge remains
	 * stopped until execution is explicitly started.
	 */
	nes::apu::debug_set_audio_muted(false);
	nes::ppu::system_paused = false;

	if (fAudioStream) {
		fAudioStream->ClearBuffer();
		fAudioStream->SetMuted(false);
	}

	// Discard instruction history belonging to the previous cartridge.
	nes::cpu::debug_clear_instruction_trace();

	// -------------------------------------------------------------------------
	// Refresh the ROM information window.
	// -------------------------------------------------------------------------

	if (fROMInfoWindow) {
		if (fROMInfoWindow->Lock()) {
			fROMInfoWindow->Refresh();
			fROMInfoWindow->Unlock();
		}
	}

	// -------------------------------------------------------------------------
	// Synchronize debugger expansion-audio tabs with the new mapper.
	// -------------------------------------------------------------------------

	if (fAPUExplorerWindow != nullptr) {
		if (fAPUExplorerWindow->Lock()) {
			fAPUExplorerWindow->UpdateExpansionTab();
			fAPUExplorerWindow->Unlock();
		}
	}

	if (fAPUStatusWindow != nullptr) {
		if (fAPUStatusWindow->Lock()) {
			fAPUStatusWindow->UpdateExpansionTab();
			fAPUStatusWindow->Unlock();
		}
	}

	if (fAPUScopeWindow != nullptr) {
		if (fAPUScopeWindow->Lock()) {
			fAPUScopeWindow->UpdateExpansionTab();
			fAPUScopeWindow->Unlock();
		}
	}

	// Refresh debugger contents for the newly loaded cartridge.
	InvalidateDebugViews();
	ResetCPUDisasmWindow(fCPUDisasmWindow);
	ResetAPUFrameSequencerWindow(fAPUFrameSequencerWindow);
}


// -----------------------------------------------------------------------------
// PretendoWindow::CPUDisasmWindowClosed
//
// Clears the stored CPU Disassembly debugger window pointer and releases
// its tool-input ownership.
//
// Updates global CPU debugger activation after the window closes.
// If no execution-related debugger windows remain available, debugger
// stops are suppressed and any debugger-controlled suspension is released.
//
// Normal emulator pause and stopped emulation are preserved.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::CPUDisasmWindowClosed()
{
	fCPUDisasmWindow = nullptr;
	EndToolInput();

	UpdateDebuggerActivation();
}


// -----------------------------------------------------------------------------
// PretendoWindow::UpdateDebuggerActivation
//
// Updates the global CPU debugger-stop enable state according to the
// availability of execution-related debugger windows.
//
// Execute BreakPoints, memory watchpoints, and stack BreakPoints remain
// active while CPU Disassembly, BreakPoint Manager, or the Stack debugger
// is available.
//
// Debugger stops are suppressed when all execution-related debugger
// windows are closed or suspended for fullscreen mode.
//
// Configured debugger conditions and accumulated hit counters are
// preserved while debugger stops are suppressed.
//
// Requests originating from another window thread are dispatched to
// the main window's looper.
//
// When emulation is stopped or normally paused, the emulator mutex is
// already retained. Otherwise, acquire the mutex before modifying the
// CPU debugger state.
//
// If debugger stops are disabled while emulation is debugger-paused,
// resume normal execution after releasing the emulator mutex.
//
// Normal emulator pause and stopped emulation are preserved.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::UpdateDebuggerActivation()
{
	if (find_thread(nullptr) != Thread()) {
		PostMessage(messages::DEBUG_UPDATE_ACTIVATION);
		return;
	}

	const bool breaksEnabled = !fToolWindowsSuspendedForFullScreen
			&& (fCPUDisasmWindow || fBreakPointWindow || fStackWindow);

	/*
	 * Stopped emulation and normal pause already retain the
	 * emulator mutex.
	 */
	const bool needLock = fRunning && !fPaused;

	if (needLock && !LockMutex(2000000)) {
		std::cerr << "UpdateDebuggerActivation: timed out waiting for emulator mutex." << std::endl;
		return;
	}

	/*
	 * Apply the global debugger-stop policy without modifying
	 * individual BreakPoint definitions or accumulated hit counters.
	 */
	if (nes::cpu::debug_breaks_enabled() != breaksEnabled) {
		nes::cpu::debug_set_breaks_enabled(breaksEnabled);
	}

	/*
	 * Determine whether an unattended debugger suspension must
	 * be released.
	 *
	 * Never override normal pause or stopped emulation.
	 */
	const bool resumeExecution = !breaksEnabled && fRunning && !fPaused
			&& (fDebuggerPausedEmulation || nes::ppu::system_paused);

	if (needLock) {
		UnlockMutex();
	}

	if (resumeExecution) {
		DebugResumeExecution();
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::DebugResumeExecution
//
// Resumes normal emulator execution after a debugger-controlled stop.
//
// Requests originating from another window thread are dispatched to the main
// window's looper. The emulator execution state is then prepared and the
// emulator mutex acquired before releasing the CPU breakpoint latch.
//
// Controller input is cleared, normal audio output is restored, and debugger
// suspension is released before the emulator mutex is unlocked.
//
// Fullscreen menu availability is synchronized after clearing debugger
// suspension so fullscreen entry becomes available during normal execution.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::DebugResumeExecution()
{
	if (find_thread(nullptr) != Thread()) {
		PostMessage(messages::DEBUG_RESUME);
		return;
	}

	if (!PrepareDebuggerExecution()) {
		return;
	}

	// Release the CPU breakpoint latch and prepare the next instruction
	// boundary appropriately for the type of breakpoint that was hit.
	nes::cpu::debug_resume_past_breakpoint();

	ResumeAudioAfterDebugging();

	fDebuggerPausedEmulation = false;
	nes::ppu::system_paused = false;

	UpdateFullscreenMenuAvailability();

	UnlockMutex();

	InvalidateDebugViews();
	NotifyCPUDisasmExecutionComplete();
}


// -----------------------------------------------------------------------------
// PretendoWindow::DebugStepFrame
//
// Advances emulation toward the next PPU frame boundary under debugger control.
//
// Requests originating from another window thread are dispatched to the main
// window's looper. The debugger execution state is then prepared and the
// emulator mutex acquired before the frame is executed.
//
// Release any latched debugger stop using the CPU's reason-aware resume
// mechanism. Instruction-boundary BreakPoints and memory watchpoints require
// different handling when execution resumes.
//
// Execution may be interrupted by another debugger stop condition before
// the frame is completed.
//
// After execution, the emulator mutex is released before refreshing the
// video output and debugger views.
//
// The CPU disassembly view receives an asynchronous completion notification
// so it can update its instruction context on its own window thread.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::DebugStepFrame()
{
	if (find_thread(nullptr) != Thread()) {
		PostMessage(messages::DEBUG_STEP_FRAME);
		return;
	}

	if (!PrepareDebuggerExecution()) {
		return;
	}

	nes::cpu::debug_resume_past_breakpoint();

	nes::debug_step_frame();

	UnlockMutex();

	RedrawLastFrame();
	InvalidateDebugViews();
	NotifyCPUDisasmExecutionComplete();
}


// -----------------------------------------------------------------------------
// PretendoWindow::HighlightPaletteDebugger
//
// Sends an external palette-entry highlight request to the palette debugger when
// that debugger window is open.
//
// Parameters:
//   sprites - true for sprite palettes, false for background palettes.
//   palette - Palette index to highlight.
//   entry   - Entry index within the palette.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::HighlightPaletteDebugger (bool sprites, int32 palette, int32 entry)
{
	if (!fPaletteDebugWindow)
		return;

	if (fPaletteDebugWindow->Lock()) {
		fPaletteDebugWindow->SetExternalHighlight(sprites, palette, entry);
		fPaletteDebugWindow->Unlock();
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::JumpCPUDisasmToAddress
//
// Opens or activates the CPU disassembly window and jumps it to the requested
// CPU address.  This may be called from another debugger window's looper, so the
// CPU disassembly window must be locked before its view is modified.
//
// Parameters:
//   address - CPU address to show in the disassembly view.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::JumpCPUDisasmToAddress (uint16 address)
{
	if (!fCPUDisasmWindow) {
		fCPUDisasmWindow = new CPUDisasmWindow(this);

		BeginToolInput();

		fCPUDisasmWindow->Show();
	} else {
		fCPUDisasmWindow->Activate(true);
	}

	if (!fCPUDisasmWindow) {
		return;
	}

	if (fCPUDisasmWindow->Lock()) {
		fCPUDisasmWindow->JumpToAddress(address);
		fCPUDisasmWindow->Unlock();
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::IsEmulatorRunning
//
// Returns whether the emulator session has been started.
//
// A loaded ROM does not necessarily mean the emulator is running.  Before the
// user starts execution, or after Stop, fRunning is false.
//
// Parameters:
//   None.
//
// Returns:
//   true if the emulator session is active; false otherwise.
// -----------------------------------------------------------------------------
bool
PretendoWindow::IsEmulatorRunning() const
{
	return fRunning;
}


// -----------------------------------------------------------------------------
// PretendoWindow::IsEmulatorPaused
//
// Returns whether emulator execution is currently paused.
//
// This includes both the normal emulator Pause state and a debugger-controlled
// pause caused by stepping or hitting a BreakPoint.
//
// Parameters:
//   None.
//
// Returns:
//   true if emulator execution is paused; false otherwise.
// -----------------------------------------------------------------------------
bool
PretendoWindow::IsEmulatorPaused() const
{
	return (fPaused || fDebuggerPausedEmulation);
}


// -----------------------------------------------------------------------------
// PretendoWindow::CaptureCPUTraceSnapshot
//
// Captures a coherent chronological snapshot of the CPU execution trace.
//
// This function must be called from the main emulator window looper so
// semaphore ownership and emulator lifecycle transitions can be coordinated
// with the existing execution-control operations.
//
// When emulation is stopped or normally paused, the emulator semaphore is
// already retained by the main window. Do not reacquire it in those states.
//
// During normal execution or debugger-controlled suspension, acquire the
// emulator semaphore before copying the CPU trace and release it immediately
// afterward.
//
// No debugger window locking, instruction decoding, or drawing is performed
// while acquiring the snapshot.
//
// Parameters:
//   entries  - Destination buffer receiving chronological trace entries.
//   capacity - Maximum number of entries the destination can hold.
//   count    - Receives the number of successfully copied trace entries.
//
// Returns:
//   true if snapshot acquisition succeeded, including an empty snapshot;
//   false if the destination is invalid, the calling thread is incorrect,
//   or exclusive access to the emulation core could not be obtained.
// -----------------------------------------------------------------------------
bool
PretendoWindow::CaptureCPUTraceSnapshot (nes::cpu::trace_entry_t *entries,
										uint32 capacity, uint32 &count)
{
	count = 0;

	if (!entries || capacity == 0) {
		return false;
	}

	/*
	 * Emulator lifecycle state must be inspected from the main window
	 * looper, not from an independently running debugger window.
	 */
	if (find_thread(nullptr) != Thread()) {
		return false;
	}

	if (!fMutex) {
		return false;
	}

	/*
	 * An unloaded cartridge has no execution trace to present.
	 */
	if (!nes::cart.mapper()) {
		return true;
	}

	/*
	 * Stopped and normally paused emulation already retain the
	 * emulator semaphore.
	 *
	 * Debugger-controlled suspension does not retain it, so exclusive
	 * access is still required when fRunning is true and fPaused is false.
	 */
	const bool needLock = fRunning && !fPaused;

	if (needLock && !LockMutex(2000000)) {
		return false;
	}

	/*
	 * Copy the retained CPU execution trace while the emulation core
	 * cannot modify its circular buffer.
	 */
	count = nes::cpu::debug_copy_trace(entries, capacity);

	/*
	 * Release only the semaphore acquired by this function.
	 *
	 * Preserve the retained semaphore when emulation is stopped or
	 * normally paused.
	 */
	if (needLock) {
		UnlockMutex();
	}

	return true;
}


// -----------------------------------------------------------------------------
// PretendoWindow::HandleCPUTraceSnapshotRequest
//
// Handles an asynchronous CPU execution trace snapshot request from a
// debugger view.
//
// The requesting view supplies a reply messenger and request identifier.
// The messenger allows the snapshot to be delivered without retaining a
// raw pointer to the requesting debugger window or view.
//
// A coherent chronological copy of the CPU trace is acquired before the
// reply message is constructed. Any emulator semaphore acquired during
// snapshot acquisition is released before the reply is sent.
//
// Trace entries are copied into the reply message itself, so the receiving
// view does not depend on the lifetime of this function's temporary buffer.
//
// Parameters:
//   message - Incoming CPU trace snapshot request.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::HandleCPUTraceSnapshotRequest (BMessage *message)
{
	if (!message) {
		return;
	}

	BMessenger replyTo;

	if (message->FindMessenger("reply_to", &replyTo) != B_OK) {
		return;
	}

	if (!replyTo.IsValid()) {
		return;
	}

	int64 requestID = 0;

	if (message->FindInt64("request_id", &requestID) != B_OK) {
		return;
	}

	/*
	 * Allocate temporary storage for the complete retained CPU trace.
	 *
	 * This storage remains private to the main window looper and is
	 * never accessed directly by the requesting debugger view.
	 */
	nes::cpu::trace_entry_t entries[nes::cpu::CPU_TRACE_CAPACITY];

	uint32 count = 0;

	const bool success = CaptureCPUTraceSnapshot(
		entries, nes::cpu::CPU_TRACE_CAPACITY, count);

	// begin temporary

	// TEMPORARY DIAGNOSTIC I11.A.D1
	//
	// Detect consecutive retained trace entries containing BEQ $C934
	// at $C936, then dump the surrounding raw CPU trace entries.

	static bool sTraceDiagnosticPrinted = false;

	if (success && !sTraceDiagnosticPrinted && count >= 2) {
		for (uint32 i = 1; i < count; i++) {
			const nes::cpu::trace_entry_t &previous = entries[i - 1];
			const nes::cpu::trace_entry_t &current = entries[i];

			if (previous.pc != 0xc936 || current.pc != 0xc936) {
				continue;
			}

			if (previous.bytes[0] != 0xf0 || previous.bytes[1] != 0xfc
					|| current.bytes[0] != 0xf0 || current.bytes[1] != 0xfc) {
				continue;
			}

			if (current.cycle <= previous.cycle
					|| current.cycle - previous.cycle != 6) {
				continue;
			}

			sTraceDiagnosticPrinted = true;

			const uint32 first = (i > 16) ? i - 16 : 0;
			const uint32 last = (i + 17 < count) ? i + 17 : count;

			printf("\n[I11.A.D1 RAW CPU TRACE]\n");
			printf("count=%u suspicious_index=%u\n",
				(unsigned)count, (unsigned)i);

			for (uint32 j = first; j < last; j++) {
				const nes::cpu::trace_entry_t &entry = entries[j];

				printf(
					"[%04u] cycle=%llu PC=%04X "
					"bytes=%02X %02X %02X "
					"A=%02X X=%02X Y=%02X S=%02X P=%02X\n",
					(unsigned)j,
					(unsigned long long)entry.cycle,
					(unsigned)entry.pc,
					(unsigned)entry.bytes[0],
					(unsigned)entry.bytes[1],
					(unsigned)entry.bytes[2],
					(unsigned)entry.a,
					(unsigned)entry.x,
					(unsigned)entry.y,
					(unsigned)entry.s,
					(unsigned)entry.p
				);
			}

			printf("[I11.A.D1 END RAW CPU TRACE]\n\n");

			break;
		}
	}
	// end temporary




	/*
	 * Construct the reply only after synchronized trace acquisition
	 * has completed.
	 */
	BMessage reply(messages::DEBUG_CPU_TRACE_SNAPSHOT);

	if (reply.AddInt64("request_id", requestID) != B_OK) {
		return;
	}

	if (reply.AddBool("success", success) != B_OK) {
		return;
	}

	if (reply.AddInt32("count", static_cast<int32>(count)) != B_OK) {
		return;
	}

	/*
	 * An empty snapshot is a valid result and requires no trace payload.
	 *
	 * AddData() copies the supplied bytes into the BMessage, allowing
	 * the temporary trace buffer to be discarded when this function
	 * returns.
	 */
	if (success && count > 0) {
		const ssize_t dataSize = static_cast<ssize_t>(
			count * sizeof(nes::cpu::trace_entry_t));

		if (reply.AddData("entries", B_RAW_TYPE, entries,
						 dataSize) != B_OK) {
			return;
		}
	}

	/*
	 * Deliver the reply without waiting for the debugger view to process
	 * it. A closed debugger window or unavailable message port must not
	 * block the main emulator looper.
	 */
	replyTo.SendMessage(&reply, static_cast<BHandler *>(nullptr), 0);
}


// -----------------------------------------------------------------------------
// PretendoWindow::InvalidateDebugViews
//
// Refreshes open debugger/tool windows after a debugger-controlled state
// change, such as single-stepping one CPU instruction.
//
// CPUDisasmWindow is refreshed separately following debugger execution
// commands through NotifyCPUDisasmExecutionComplete().
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::InvalidateDebugViews()
{
	InvalidateWindowContents(fROMInfoWindow);
	InvalidateWindowContents(fPaletteWindow);

	InvalidateWindowContents(fPatternTable1Window);
	InvalidateWindowContents(fPatternTable2Window);

	InvalidateWindowContents(fNameTable1Window);
	InvalidateWindowContents(fNameTable2Window);
	InvalidateWindowContents(fNameTable3Window);
	InvalidateWindowContents(fNameTable4Window);

	InvalidateWindowContents(fInputWindow);

	InvalidateWindowContents(fPaletteDebugWindow);
	InvalidateWindowContents(fOAMDebugWindow);

	InvalidateWindowContents(fPPUStatusWindow);
	InvalidateWindowContents(fPPUWriteLogWindow);
	InvalidateWindowContents(fPPUMemoryWindow);

	// CPU disassembly refresh is dispatched separately after debugger
	// execution commands have completed.

	InvalidateWindowContents(fCPUStatusWindow);
	InvalidateWindowContents(fCPUMemoryWindow);
	InvalidateWindowContents(fCPUTraceWindow);
	InvalidateWindowContents(fZeroPageWindow);
	InvalidateWindowContents(fStackWindow);
	InvalidateWindowContents(fBreakPointWindow);

	InvalidateWindowContents(fAPUStatusWindow);
	InvalidateWindowContents(fAPUWriteLogWindow);
	InvalidateWindowContents(fAPUExplorerWindow);
	InvalidateWindowContents(fAPUScopeWindow);
	InvalidateWindowContents(fAPUFrameSequencerWindow);

	InvalidateWindowContents(fMapperExplorerWindow);
}

// -----------------------------------------------------------------------------
// PretendoWindow::ClearPaletteDebuggerHighlight
//
// Clears any external highlight currently displayed by the palette debugger
// window, when that window is open.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::ClearPaletteDebuggerHighlight()
{
	if (!fPaletteDebugWindow)
		return;

	if (fPaletteDebugWindow->Lock()) {
		fPaletteDebugWindow->ClearExternalHighlight();
		fPaletteDebugWindow->Unlock();
	}
}



// -----------------------------------------------------------------------------
// PretendoWindow::LoadSettings
//
// Loads persisted window position, video scale, ROM directory, and input
// bindings from the Pretendo settings file.
//
// When double-size mode is enabled, the windowed bitmap is recreated at
// 512x480 so the MMX blitter can produce native doubled pixels instead
// of relying on app_server bitmap scaling.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::LoadSettings()
{
	BString path = Settings::configDirectory().c_str();
	path += "/pretendo_window";

	BFile file;
	status_t status;
	off_t size;

	status = file.SetTo(path, B_READ_WRITE | B_CREATE_FILE);

	if (status == B_OK) {
		file.GetSize(&size);

		/*
		 * Initialize default settings when the file is empty.
		 */
		if (size == 0) {
			CenterOnScreen();

			const int32 x = Frame().left;
			const int32 y = Frame().top;
			const bool doubled = false;
			const BString romPath = "/boot/home";

			fSettingsMessage->AddInt32("window_x", x);
			fSettingsMessage->AddInt32("window_y", y);
			fSettingsMessage->AddBool("double_size", doubled);
			fSettingsMessage->AddString("rom_dir", romPath);

			fSettingsMessage->AddInt8("input_up_key", default_keys::UP);
			fSettingsMessage->AddInt8("input_down_key", default_keys::DOWN);
			fSettingsMessage->AddInt8("input_left_key", default_keys::LEFT);
			fSettingsMessage->AddInt8("input_right_key", default_keys::RIGHT);
			fSettingsMessage->AddInt8("input_select_key", default_keys::SELECT);
			fSettingsMessage->AddInt8("input_start_key", default_keys::START);
			fSettingsMessage->AddInt8("input_b_key", default_keys::B);
			fSettingsMessage->AddInt8("input_a_key", default_keys::A);

			fSettingsMessage->Flatten(&file);

			MoveTo(x, y);
			fROMDirectory = romPath;

			fUpKey = default_keys::UP;
			fDownKey = default_keys::DOWN;
			fLeftKey = default_keys::LEFT;
			fRightKey = default_keys::RIGHT;
			fSelectKey = default_keys::SELECT;
			fStartKey = default_keys::START;
			fBKey = default_keys::B;
			fAKey = default_keys::A;

			/*
			 * The constructor already creates a native-size bitmap.
			 */
		} else {

			status = fSettingsMessage->Unflatten(&file);

			if (status == B_OK) {
				int32 x = 0;
				int32 y = 0;
				bool doubled = false;
				BString romPath;

				int8 up = default_keys::UP;
				int8 down = default_keys::DOWN;
				int8 left = default_keys::LEFT;
				int8 right = default_keys::RIGHT;
				int8 select = default_keys::SELECT;
				int8 start = default_keys::START;
				int8 b = default_keys::B;
				int8 a = default_keys::A;

				fSettingsMessage->FindInt32("window_x", &x);
				fSettingsMessage->FindInt32("window_y", &y);
				fSettingsMessage->FindBool("double_size", &doubled);
				fSettingsMessage->FindString("rom_dir", &romPath);

				fSettingsMessage->FindInt8("input_up_key", &up);
				fSettingsMessage->FindInt8("input_down_key", &down);
				fSettingsMessage->FindInt8("input_left_key", &left);
				fSettingsMessage->FindInt8("input_right_key", &right);
				fSettingsMessage->FindInt8("input_select_key", &select);
				fSettingsMessage->FindInt8("input_start_key", &start);
				fSettingsMessage->FindInt8("input_b_key", &b);
				fSettingsMessage->FindInt8("input_a_key", &a);

				MoveTo(x, y);

				/*
				 * Configure the real bitmap dimensions before
				 * applying the saved window size.
				 */
				ConfigureWindowedBitmap(doubled);

				const int32 scale = fDoubled ? 2 : 1;

				ResizeTo(
					screen_size::WIDTH * scale,
					screen_size::HEIGHT * scale);

				fROMDirectory = romPath;

				fUpKey = up;
				fDownKey = down;
				fLeftKey = left;
				fRightKey = right;
				fSelectKey = select;
				fStartKey = start;
				fBKey = b;
				fAKey = a;
			}
		}
	}
}


// -----------------------------------------------------------------------------
// PretendoWindow::SaveSettings
//
// Saves window position, scale, ROM directory, and input bindings to the
// Pretendo settings file.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
PretendoWindow::SaveSettings()
{
	// assemble path
	BString path = Settings::configDirectory().c_str();
	path += "/pretendo_window";

	BFile file;
	status_t status;
	off_t size;

	// load settings file
	status = file.SetTo(path, B_READ_WRITE|B_CREATE_FILE);

	if (status == B_OK) {
		file.GetSize(&size);

		if (size == 0) {
			// file is empty, stash default settings
			fSettingsMessage->AddInt32("window_x", Frame().left);
			fSettingsMessage->AddInt32("window_y", Frame().top);
			fSettingsMessage->AddBool("double_size", false);
			fSettingsMessage->AddString("rom_dir", "/boot/home");

			fSettingsMessage->AddInt8("input_up_key", default_keys::UP);
			fSettingsMessage->AddInt8("input_down_key", default_keys::DOWN);
			fSettingsMessage->AddInt8("input_left_key", default_keys::LEFT);
			fSettingsMessage->AddInt8("input_right_key", default_keys::RIGHT);
			fSettingsMessage->AddInt8("input_select_key", default_keys::SELECT);
			fSettingsMessage->AddInt8("input_start_key", default_keys::START);
			fSettingsMessage->AddInt8("input_b_key", default_keys::B);
			fSettingsMessage->AddInt8("input_a_key", default_keys::A);
		} else {
			// replace old settings
			fSettingsMessage->ReplaceInt32("window_x", Frame().left);
			fSettingsMessage->ReplaceInt32("window_y", Frame().top);
			fSettingsMessage->ReplaceBool("double_size", fDoubled);
			fSettingsMessage->ReplaceString("rom_dir", fROMDirectory);

			fSettingsMessage->ReplaceInt8("input_up_key", fUpKey);
			fSettingsMessage->ReplaceInt8("input_down_key", fDownKey);
			fSettingsMessage->ReplaceInt8("input_left_key", fLeftKey);
			fSettingsMessage->ReplaceInt8("input_right_key", fRightKey);
			fSettingsMessage->ReplaceInt8("input_select_key", fSelectKey);
			fSettingsMessage->ReplaceInt8("input_start_key", fStartKey);
			fSettingsMessage->ReplaceInt8("input_b_key", fBKey);
			fSettingsMessage->ReplaceInt8("input_a_key", fAKey);
		}

		// write to file
		fSettingsMessage->Flatten(&file);
	} else {
		// eli: handle error if we can't open the file?
	}
}
