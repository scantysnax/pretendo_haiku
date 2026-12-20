
#ifndef _PRETENDO_WINDOW_H_
#define _PRETENDO_WINDOW_H_

#include <Alert.h>
#include <Application.h>
#include <Bitmap.h>
#include <Menu.h>
#include <MenuBar.h>
#include <MenuItem.h>
#include <Messenger.h>
#include <RecentItems.h>
#include <Screen.h>
#include <Window.h>

#include <atomic>
#include <iostream>


// Forward declarations required for circular header dependencies.
// Tool-window headers may include PretendoWindow.h before their
// own class definitions have been encountered.
class APUExplorerWindow;
class APUWriteLogWindow;
class CPUTraceWindow;
class CPUDisasmWindow;
class CPUStatusWindow;
class InputWindow;
class NameTableWindow;
class PaletteDebugWindow;
class PPUStatusWindow;
class PPUMemoryWindow;
class PPUWriteLogWindow;
class PretendoView;
class StackWindow;
class ZeroPageWindow;


#include "APUExplorerWindow.h"
#include "APUFrameSequencerView.h"
#include "APUFrameSequencerWindow.h"
#include "APUScopeWindow.h"
#include "APUStatusWindow.h"
#include "APUWriteLogWindow.h"
#include "AudioStream.h"
#include "BreakPointWindow.h"
#include "Controller.h"
#include "CPUMemoryView.h"
#include "CPUDisasmWindow.h"
#include "CPUMemoryWindow.h"
#include "CPUStatusWindow.h"
#include "CPUTraceWindow.h"
#include "Input.h"
#include "InputWindow.h"
#include "MapperExplorerWindow.h"
#include "MenuBarIcon.h"
#include "Mutex.h"
#include "NameTableWindow.h"
#include "OAMDebugWindow.h"
#include "Palette.h"
#include "PaletteWindow.h"
#include "PaletteDebugWindow.h"
#include "PatternTableView.h"
#include "PPUMemoryWindow.h"
#include "PPUStatusWindow.h"
#include "PPUWriteLogWindow.h"
#include "PretendoView.h"
#include "ROMFilePanel.h"
#include "ROMInfoWindow.h"
#include "VideoScreen.h"
#include "StackWindow.h"
#include "ZeroPageWindow.h"

#include "asm/blitters.h"
#include "asm/copies.h"


struct latched_scroll_t {
	std::atomic<uint32> scroll_x {0};
	std::atomic<uint32> scroll_y {0};
	std::atomic<uint32> frame_id {0};
};


class PretendoWindow : public BWindow, public nes::FrameOutput
{
	public:
	typedef enum : uint32 {
		// file
		ROM_LOADED = 	'LOAD',
		SHOW_OPEN = 	'OPEN',
		LOAD_RECENT = 	'RCNT',
		FREE_ROM = 		'FREE',
		SHOW_ABOUT = 	'ABOU',
		ROM_INFO = 		'INFO',
		QUIT = 			'QUIT',
		// emulator
		CPU_RUN = 	'RUN ',
		CPU_STOP = 	'STOP',
		CPU_PAUSE =	'PAUS',
		RST_SOFT = 	'SOFT',
		RST_HARD = 	'HARD',
		// debugger execution
		DEBUG_STEP_INSTRUCTION =	'DSIN',
		DEBUG_STEP_FRAME =			'DSFR',
		DEBUG_RESUME =				'DRUN',
		// video
		CHANGE_RENDER = 	'CHRN',
		DRAW_BITMAP = 		'DRAW',
		ENTER_FULLSCREEN = 	'ENFS',
		LEAVE_FULLSCREEN = 	'LVFS',
		FULLSCREEN_READY = 	'FSRD',
		FULLSCREEN_FAILED = 'FSFL',
		// input
		CFG_INPUT = 'CFGI',
		// rom directory
		SET_ROMDIR = 	'ROMD',
		RECV_ROM_DIR = 	'RECV',
		// sound channel enable/disable
		ENABLE_SQ1 = 	'SQR1',
		ENABLE_SQ2 = 	'SQR2',
		ENABLE_TRI = 	'TRIA',
		ENABLE_NOISE = 	'NOIS',
		ENABLE_DMC = 	'DPCM',
		ENABLE_EXP =	'EXPA',
		// tools
		ADJ_PALETTE =				'ADJP',
		VIEW_PTNTBL1 = 				'PTB1',
		VIEW_PTNTBL2 = 				'PTB2',
		VIEW_NTBL1 = 				'NTB1',
		VIEW_NTBL2 = 				'NTB2',
		VIEW_NTBL3 = 				'NTB3',
		VIEW_NTBL4 = 				'NTB4',
		VIEW_PALDBG =				'PDBG',
		VIEW_OAMDBG = 				'OAMD',
		VIEW_PPUSTAT =				'STAT',
		VIEW_PPULOG =				'WLOG',
		VIEW_PPUMEM = 				'PPUM',
		VIEW_CPUSTAT = 				'CPUS',
		VIEW_CPUDISASM = 			'CPUD',
		VIEW_CPUMEM = 				'CPUM',
		VIEW_CPUTRACE = 			'CPUT',
		VIEW_ZERO_PAGE = 			'ZPAG',
		VIEW_STACK = 				'VSTK',
		VIEW_BREAKPOINTS =			'BRPT',
		VIEW_APUSTATUS = 			'APUS',
		VIEW_APULOG = 				'APUW',
		VIEW_APUEXPLORER =			'APUE',
		VIEW_APUSCOPE = 			'SCOP',
		VIEW_APU_FRAMESEQ =			'VAFS',
		VIEW_MAPPER_EXPLORER = 		'MAPX',
		// misc.
		DEBUG_UPDATE_ACTIVATION =	'DBUA',
		DEBUG_REQUEST_CPU_TRACE	= 	'DRCT',
		DEBUG_CPU_TRACE_SNAPSHOT =	'DCTS',
	} messages;

	private:
	typedef enum : uint8 {
		UP = 		0x57,
		DOWN = 		0x62,
		LEFT = 		0x61,
		RIGHT = 	0x63,
		SELECT = 	0x3c,
		START = 	0x3d,
		B = 		0x4c,
		A = 		0x4d
	} default_keys;

	private:
	typedef enum : int32 {
		WIDTH = 		256,
		HEIGHT = 		240,
		MENU_HEIGHT = 	21
	} screen_size;

	private:
	typedef enum : int32 {
		NONE = 		 0,
		BITMAP = 	 1,
		OVERLAY = 	 2,
		FULLSCREEN = 3
	} video_framework;


	private:
	typedef struct {
		uint8 *bits;
		color_space pixel_format;
		int32 pixel_width;	// in bytes
		int32 row_bytes;
	} video_buffer_t;


	public:
			PretendoWindow();
	virtual ~PretendoWindow();


	// inherited from BWindow
	public:
	virtual void MessageReceived (BMessage *message);
	virtual bool QuitRequested();

	virtual void Zoom (BPoint origin, float width, float height);
	virtual void WindowActivated (bool flag);
	virtual void MenusBeginning();
	virtual void MenusEnded();
	virtual void ResizeTo (float x, float y);

	// menu
	private:
	void AddMenu();

	// handlers for ui
	private:
	void LoadROMPath (const char *path);
	void OnLoadROM (BMessage *message);
	void OnFreeROM();
	void OnROMInfo();
	void OnQuit();
	void OnRun();
	void OnStop();
	void OnPause();
	void OnSoftReset();
	void OnHardReset();
	void OnConfigureInput();
	void OnSetRomDirectory();
	void OnAdjustPalette();
	void OnViewPatternTable1();
	void OnViewPatternTable2();
	void OnViewNameTable1();
	void OnViewNameTable2();
	void OnViewNameTable3();
	void OnViewNameTable4();
	void OnAudioSquare1();
	void OnAudioSquare2();
	void OnAudioTriangle();
	void OnAudioNoise();
	void OnAudioDMC();

	void OnExpansionAudio (BMessage *message);
	void UpdateExpansionAudioMenu();
	void UpdateFullscreenMenuAvailability();

	void OnReceiveRomDirectory (BMessage *message);
	void OnViewPaletteDebugger();
	void OnViewOAMDebugger();
	void OnViewPPUStatusWindow();
	void OnViewPPUWriteLogWindow();
	void OnViewPPUMemoryWindow();
	void OnViewCPUStatusWindow();
	void OnViewCPUDisasmWindow();
	void OnViewCPUMemoryWindow();
	void OnViewCPUTraceWindow();
	void OnViewStackWindow();
	void OnViewZeroPageWindow();
	void OnViewBreakPointWindow();
	void OnViewAPUStatusWindow();
	void OnViewAPUWriteLogWindow();
	void OnViewAPUExplorerWindow();
	void OnViewAPUScopeWindow();
	void OnViewAPUFrameSequencerWindow();
	void OnViewMapperExplorerWindow();

	// video stuff
	private:
	void (PretendoWindow::*LineRenderer)(uint8 *dest, const uint32_t *source);
	void RenderLine8 (uint8 *dest, const uint32_t *source);
	void RenderLine16 (uint8 *dest, const uint32_t *source);
	void RenderLine32 (uint8 *dest, const uint32_t *source);
	void ClearBitmap (bool overlay);
	void SetRenderer (color_space cs);
	void SetFrontBuffer (uint8 *bits, color_space cs, int32 pixel_width, int32 rowbytes);
	void ChangeFramework (video_framework fw);
	void BlitScreen();
	void ClearDirty();
	void DrawBitmap();
	void DrawOverlay();
	void DrawFullScreen();
	void RedrawLastFrame();
	void ClearVideoView();
	void ForceFullRedraw();
	void ForceFullBitmapRedraw();
	bool ConfigureWindowedBitmap(bool doubled);

	// video interface
	public:
	void submit_scanline (int scanline, const uint32_t *source);
	void set_palette (const color_emphasis_t *intensity, const rgb_color_t *pal);
	void start_frame();
	void end_frame();

	public:
	virtual void SubmitScanline(int32_t y, const uint32_t *pixels);

	// settings
	private:
	void LoadSettings();
	void SaveSettings();
	BMessage *fSettingsMessage = nullptr;

	// menu
	private:
	PretendoView *fView = nullptr;
	BMenuBar *fMenuBar = nullptr;
	BMenu *fFileMenu = nullptr;
	BMenu *fEmuMenu = nullptr;
	BMenu *fSettingsMenu = nullptr;
	BMenu *fVideoMenu = nullptr;
	BMenu *fAudioMenu = nullptr;
	BMenu *fExpansionAudioMenu = nullptr;
	BMenu *fToolMenu = nullptr;
	BMenu *fCPUToolMenu = nullptr;
	BMenu *fPPUToolMenu = nullptr;
	BMenu *fAPUToolMenu = nullptr;
	BMenu *fPatternTableMenu = nullptr;
	BMenu *fNameTableMenu = nullptr;
	MenuBarIcon *fMenuBarIcon = nullptr;
	int32 fMenuHeight;


	// panels
	private:
	ROMFilePanel *fOpenPanel = nullptr;
	BFilePanel *fROMDirectoryPanel = nullptr;

	// palettes
	private:
	uint8 *fLineOffsets[screen_size::HEIGHT];
	int32 fPixelWidth;
	uint8 fPalette8[8][64];
	uint16 fPalette16[8][64];
	uint32 fPalette32[8][64];
	uint32 fPaletteY[65536];
	uint32 fPaletteYCbCr[65536];
	uint8 *fMappedPalette[8];

	public:
	uint8 *Palette() {
		return fMappedPalette[0];
	}

	// video
	private:
	video_framework fFramework = video_framework::NONE;
	video_framework fPrevFramework = video_framework::NONE;
	BBitmap *fBitmap = nullptr;
	BBitmap *fOverlayBitmap = nullptr;
	uint8 *fBitmapBits = nullptr;
	uint8 *fOverlayBits = nullptr;
	area_id fBitsArea = B_ERROR;
	area_id fDirtyArea = B_ERROR;
	video_buffer_t fBackBuffer;
	video_buffer_t fFrontBuffer;
	video_buffer_t fDirtyBuffer;

	VideoScreen *fVideoScreen = nullptr;
	bool fFullScreen = false;
	bool fFrameworkChanging = false;
	bool fDoubled = false;
	int32 fClear = 0;
	bool fForceFullBitmapRedraw = false;

	public:
	bool IsFullScreen() const {
		return fFullScreen;
	};

	void FinishExitFullScreen();

	// sound
	private:
	AudioStream *fAudioStream = nullptr;
	void MuteAudioForDebugging();
	void ResumeAudioAfterDebugging();

	private:
	static constexpr size_t kHostAudioBlockSize =
							nes::apu::kOutputFrequency / nes::apu::kFrameRate;

	uint8 fHostAudioBuffer[kHostAudioBlockSize] = {};
	size_t fHostAudioBufferCount = 0;
	void ClearAudioStaging();

	// children
	private:
	ROMInfoWindow *fROMInfoWindow = nullptr;
	PaletteWindow *fPaletteWindow = nullptr;
	PatternTableWindow *fPatternTable1Window = nullptr;
	PatternTableWindow *fPatternTable2Window = nullptr;
	NameTableWindow *fNameTable1Window = nullptr;
	NameTableWindow *fNameTable2Window = nullptr;
	NameTableWindow *fNameTable3Window = nullptr;
	NameTableWindow *fNameTable4Window = nullptr;
	InputWindow *fInputWindow = nullptr;
	PaletteDebugWindow *fPaletteDebugWindow = nullptr;
	OAMDebugWindow *fOAMDebugWindow = nullptr;
	PPUStatusWindow *fPPUStatusWindow = nullptr;
	PPUWriteLogWindow *fPPUWriteLogWindow = nullptr;
	PPUMemoryWindow *fPPUMemoryWindow = nullptr;
	CPUStatusWindow *fCPUStatusWindow = nullptr;
	CPUDisasmWindow *fCPUDisasmWindow = nullptr;
	CPUMemoryWindow *fCPUMemoryWindow = nullptr;
	CPUTraceWindow *fCPUTraceWindow = nullptr;
	StackWindow *fStackWindow = nullptr;
	ZeroPageWindow *fZeroPageWindow = nullptr;
	BreakPointWindow *fBreakPointWindow = nullptr;
	APUStatusWindow *fAPUStatusWindow = nullptr;
	APUWriteLogWindow *fAPUWriteLogWindow = nullptr;
	APUExplorerWindow *fAPUExplorerWindow = nullptr;
	APUScopeWindow *fAPUScopeWindow = nullptr;
	APUFrameSequencerWindow *fAPUFrameSequencerWindow = nullptr;
	MapperExplorerWindow *fMapperExplorerWindow = nullptr;

	private:
	BString fROMDirectory = nullptr;

	// thread stuff
	private:
	thread_id fThread = B_BAD_THREAD_ID;
	static status_t emulator_thread (void *data);
	bool fRunning = false;
	bool fPaused = false;

	// mutex
	private:
	Mutex const *fMutex = nullptr;

	public:
	bool LockMutex() const {
		if (!fMutex) {
			return false;
		}

		return fMutex->Lock();
	}


	bool LockMutex (bigtime_t timeOut) const {
		if (!fMutex) {
			return false;
		}

		return fMutex->Lock(timeOut);
	}


	bool UnlockMutex() const {
		if (!fMutex) {
			return false;
		}

		return fMutex->Unlock();
	}

	private:
	latched_scroll_t fLatchedScroll;

	public:
	// called by emulator thread
	virtual void SetLatchedScroll (uint32_t x, uint32_t y) {
		fLatchedScroll.scroll_x.store(x, std::memory_order_relaxed);
		fLatchedScroll.scroll_y.store(y, std::memory_order_relaxed);
		fLatchedScroll.frame_id.fetch_add(1, std::memory_order_release);
	}

	public:
	// called by ui thread
	bool GetLatchedScroll (uint32 &x, uint32 &y, uint32 &frameId) const {
		frameId = fLatchedScroll.frame_id.load(std::memory_order_acquire);
		x = fLatchedScroll.scroll_x.load(std::memory_order_relaxed);
		y = fLatchedScroll.scroll_y.load(std::memory_order_relaxed);
		return true;
	}

	// debug things
	public:
	void ConnectDebugViews();
	void DebugStepInstruction();
	void DebugResumeExecution();
	void DebugStepFrame();
	void InvalidateDebugViews();
	void JumpCPUDisasmToAddress (uint16 address);
	void UpdateDebuggerActivation();

	private:
	void StartEmulatorForRunning();
	void EnsureDebugSessionStarted();
	bool PrepareDebuggerExecution();
	void NotifyCPUDisasmExecutionComplete();
	bool fDebuggerPausedEmulation = false;

	 // emulator state
	public:
	bool IsEmulatorRunning() const;
	bool IsEmulatorPaused() const;
	
		// CPU trace snapshot acquisition
	private:
	bool CaptureCPUTraceSnapshot (nes::cpu::trace_entry_t *entries,
								  uint32 capacity, uint32 &count);
	void HandleCPUTraceSnapshotRequest (BMessage *message);

	// close callbacks
	public:
	void ROMInfoWindowClosed();
	void PaletteWindowClosed();
	void InputWindowClosed();
	void PatternTable1WindowClosed();
	void PatternTable2WindowClosed();
	void NameTableWindowClosed (int32 which);
	void PaletteDebugWindowClosed();
	void OAMDebugWindowClosed();
	void PPUStatusWindowClosed();
	void PPUWriteLogWindowClosed();
	void PPUMemoryWindowClosed();
	void CPUStatusWindowClosed();
	void CPUDisasmWindowClosed();
	void CPUMemoryWindowClosed();
	void CPUTraceWindowClosed();
	void StackWindowClosed();
	void ZeroPageWindowClosed();
	void BreakPointWindowClosed();
	void APUStatusWindowClosed();
	void APUWriteLogWindowClosed();
	void APUExplorerWindowClosed();
	void APUScopeWindowClosed();
	void APUFrameSequencerWindowClosed();
	void MapperExplorerWindowClosed();

	public:
	void HighlightPaletteDebugger (bool sprites, int32 palette, int32 entry = -1);
	void ClearPaletteDebuggerHighlight();

	// keyboard/input
	public:
	void HandleEmulatorKey (int32 key, bool pressed);
	void ClearControllerInput();
	void CheckKey (int32 index, int32 key);
	void ReadKeyStates();
	key_info fKeyStates;
	bool fToolInputActive = false;

	// tool things
	private:
	void BeginToolInput();
	void EndToolInput();
	void ResetToolInput();
	bool ToolInputActive() const;
	bool ShouldPollGlobalInput() const;
	int32 CountVisibleToolWindows() const;
	int32 fToolInputDepth = 0;
	bool fToolWindowsSuspendedForFullScreen = false;

	// fullscreen things
	private:
	bool SuspendToolWindowsForFullScreen();
	void RestoreToolWindowsAfterFullScreen();
	bool HideToolWindowForFullScreen (BWindow *window);
	void ShowToolWindowAfterFullScreen (BWindow *window, bool wasVisible);


	// debug children things
	private:
	bool fWasROMInfoWindowVisibleBeforeFullScreen = false;
	bool fWasPaletteWindowVisibleBeforeFullScreen = false;
	bool fWasInputWindowVisibleBeforeFullScreen = false;

	bool fWasPatternTable1WindowVisibleBeforeFullScreen = false;
	bool fWasPatternTable2WindowVisibleBeforeFullScreen = false;

	bool fWasNameTable1WindowVisibleBeforeFullScreen = false;
	bool fWasNameTable2WindowVisibleBeforeFullScreen = false;
	bool fWasNameTable3WindowVisibleBeforeFullScreen = false;
	bool fWasNameTable4WindowVisibleBeforeFullScreen = false;

	bool fWasPaletteDebugWindowVisibleBeforeFullScreen = false;
	bool fWasOAMDebugWindowVisibleBeforeFullScreen = false;

	bool fWasPPUStatusWindowVisibleBeforeFullScreen = false;
	bool fWasPPUWriteLogWindowVisibleBeforeFullScreen = false;
	bool fWasPPUMemoryWindowVisibleBeforeFullScreen = false;

	bool fWasCPUStatusWindowVisibleBeforeFullScreen = false;
	bool fWasCPUDisasmWindowVisibleBeforeFullScreen = false;
	bool fWasCPUMemoryWindowVisibleBeforeFullScreen = false;
	bool fWasCPUTraceWindowVisibleBeforeFullScreen = false;
	bool fWasZeroPageWindowVisibleBeforeFullScreen = false;
	bool fWasStackWindowVisibleBeforeFullScreen = false;
	bool fWasBreakPointWindowVisibleBeforeFullScreen = false;

	bool fWasAPUStatusWindowVisibleBeforeFullScreen = false;
	bool fWasAPUWriteLogWindowVisibleBeforeFullScreen = false;
	bool fWasAPUExplorerWindowVisibleBeforeFullScreen = false;
	bool fWasAPUScopeWindowVisibleBeforeFullScreen = false;
	bool fWasAPUFrameSequencerWindowVisibleBeforeFullScreen = false;

	bool fWasMapperExplorerWindowVisibleBeforeFullScreen = false;


	// keys
	private:
	uint8 fUpKey;
	uint8 fDownKey;
	uint8 fLeftKey;
	uint8 fRightKey;
	uint8 fSelectKey;
	uint8 fStartKey;
	uint8 fBKey;
	uint8 fAKey;

	public:
	uint8 UpKey() {
		return fUpKey;
	}

	uint8 DownKey() {
		return fDownKey;
	}

	uint8 LeftKey() {
		return fLeftKey;
	}

	uint8 RightKey() {
		return fRightKey;
	}

	uint8 SelectKey() {
		return fSelectKey;
	}

	uint8 StartKey() {
		return fStartKey;
	}

	uint8 BKey() {
		return fBKey;
	}

	uint8 AKey() {
		return fAKey;
	}

	public:
	void SetUpKey (uint8 key) {
		fUpKey = key;
	}

	void SetDownKey (uint8 key) {
		fDownKey = key;
	}

	void SetLeftKey (uint8 key) {
		fLeftKey = key;
	}

	void SetRightKey (uint8 key) {
		fRightKey = key;
	}

	void SetSelectKey (uint8 key) {
		fSelectKey = key;
	}

	void SetStartKey (uint8 key) {
		fStartKey = key;
	}

	void SetBKey (uint8 key) {
		fBKey = key;
	}

	void SetAKey (uint8 key) {
		fAKey = key;
	}
};


#endif // _PRETENDO_WINDOW_H_

