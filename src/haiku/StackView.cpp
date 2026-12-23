
#include <Messenger.h>

#include <cstring>
#include <type_traits>
#include <vector>

#include "StackView.h"


// -----------------------------------------------------------------------------
// StackView::StackView
//
// Creates the Stack debugger view.
//
// Parameters:
//   frame  - View frame.
//   parent - Owning PretendoWindow.
//
// Returns:
//   Constructor; no return value.
// -----------------------------------------------------------------------------
StackView::StackView(BRect frame, PretendoWindow *parent)
	: BView(frame, "stack view", B_FOLLOW_ALL, B_WILL_DRAW | B_PULSE_NEEDED | B_NAVIGABLE),
	fParent(parent)
{
	SetViewColor(B_TRANSPARENT_COLOR);
	SetLowColor(B_TRANSPARENT_COLOR);
}


// -----------------------------------------------------------------------------
// StackView::~StackView
//
// Destroys the Stack debugger view.
//
// Parameters:
//   None.
//
// Returns:
//   Destructor; no return value.
// -----------------------------------------------------------------------------
StackView::~StackView()
{
}


// -----------------------------------------------------------------------------
// StackView::AttachedToWindow
//
// Initializes the view after it is attached to a window.
//
// If a cartridge is already loaded, an initial stack snapshot is captured and
// the ROM-loaded lifecycle state is initialized.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::AttachedToWindow()
{
	BView::AttachedToWindow();

	MakeFocus(true);

	fHadROMLoaded = HasROMLoaded();

	if (fHadROMLoaded) {
		ResetDebuggerState();
		CaptureStackSnapshot();

		if (fFollowStackPointer) {
			fHasSelectedAddress = true;
			fSelectedAddress = DisplayStackPointerAddress();
		}
	}

	Invalidate();
}


// -----------------------------------------------------------------------------
// StackView::Draw
//
// Draws the complete CPU Stack debugger, including the stack summary, stack
// grid, and whichever bottom panel is currently selected:
//
//   selected-byte detail
//   stack activity history
//   heuristic Possible Call Stack
//   tracked execution stack
//
// Parameters:
//   updateRect - Area being redrawn.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::Draw (BRect updateRect)
{
	(void)updateRect;

	SetHighColor(216, 216, 216);
	FillRect(Bounds());

	DrawHeaderUI();

	if (!HasROMLoaded()) {
		BRect panel(4.0f, 88.0f, Bounds().right - 4.0f, Bounds().bottom - 8.0f);
		::DrawDebugPanel(this, panel, "CPU Stack");
		DrawNoROMMessage(panel);

		return;
	}

	DrawStackSummaryPanel();
	DrawStackGrid();

	if (fShowTrackedCallStack) {
		DrawTrackedCallStackPanel();
	} else if (fShowPossibleCallStack) {
		DrawPossibleCallStackPanel();
	} else if (fShowStackHistory) {
		DrawStackHistoryPanel();
	} else {
		DrawSelectedBytePanel();
	}
}


// -----------------------------------------------------------------------------
// StackView::KeyDown
//
// Handles keyboard shortcuts for the CPU Stack debugger.
//
// Controls:
//
//   Arrows - Move stack-byte selection.
//   F      - Toggle Follow-SP.
//   G      - Resume normal emulator execution after a debugger break.
//   H      - Toggle stack activity history.
//   K      - Toggle heuristic Possible Call Stack.
//   T      - Toggle tracked execution stack.
//   B      - Toggle SP-threshold break.
//   [ / ]  - Adjust SP break threshold.
//   S      - Toggle stack-wrap break.
//   R      - Refresh stack snapshot.
//   C      - Clear stack activity history.
//
// Manual selection disables Follow-SP and switches away from all alternate
// bottom panels so the selected stack byte can be inspected.
//
// The K, T, and H panels are mutually exclusive. C clears only stack activity
// history; it does not clear the heuristic call-stack view or the tracked
// execution stack.
//
// Parameters:
//   bytes    - Key bytes supplied by BeAPI.
//   numBytes - Number of bytes in the key sequence.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::KeyDown(const char *bytes, int32 numBytes)
{
	if (!bytes || numBytes <= 0) {
		return;
	}

	if (!HasROMLoaded()) {
		BView::KeyDown(bytes, numBytes);

		return;
	}

	switch (bytes[0]) {
		case B_LEFT_ARROW:
			if (fHasSelectedAddress) {
				MoveSelection(-1);
			}

			fFollowStackPointer = false;
			fShowStackHistory = false;
			fShowPossibleCallStack = false;
			fShowTrackedCallStack = false;

			Invalidate();
			break;

		case B_RIGHT_ARROW:
			if (fHasSelectedAddress) {
				MoveSelection(1);
			}

			fFollowStackPointer = false;
			fShowStackHistory = false;
			fShowPossibleCallStack = false;
			fShowTrackedCallStack = false;

			Invalidate();
			break;

		case B_UP_ARROW:
			if (fHasSelectedAddress) {
				MoveSelection(-16);
			}

			fFollowStackPointer = false;
			fShowStackHistory = false;
			fShowPossibleCallStack = false;
			fShowTrackedCallStack = false;

			Invalidate();
			break;

		case B_DOWN_ARROW:
			if (fHasSelectedAddress) {
				MoveSelection(16);
			}

			fFollowStackPointer = false;
			fShowStackHistory = false;
			fShowPossibleCallStack = false;
			fShowTrackedCallStack = false;

			Invalidate();
			break;

		case 'f':
		case 'F':
			fFollowStackPointer = !fFollowStackPointer;

			if (fFollowStackPointer) {
				fHasSelectedAddress = true;
				fSelectedAddress = DisplayStackPointerAddress();
			} else {
				fHasSelectedAddress = false;
			}

			Invalidate(Bounds());
			break;

		case 'g':
		case 'G':
			if (fParent) {
				fParent->DebugResumeExecution();
			}

			Invalidate();
			break;

		case 'h':
		case 'H':
			fShowStackHistory = !fShowStackHistory;
			fShowPossibleCallStack = false;
			fShowTrackedCallStack = false;

			Invalidate();
			break;

		case 'k':
		case 'K':
			fShowPossibleCallStack = !fShowPossibleCallStack;
			fShowStackHistory = false;
			fShowTrackedCallStack = false;

			Invalidate();
			break;

		case 't':
		case 'T':
			fShowTrackedCallStack = !fShowTrackedCallStack;
			fShowPossibleCallStack = false;
			fShowStackHistory = false;

			Invalidate();
			break;

		case 'b':
		case 'B':
		{
			const bool enabled = !nes::cpu::debug_stack_sp_break_enabled();
			const uint8 threshold = nes::cpu::debug_stack_sp_break_threshold();

			nes::cpu::debug_set_stack_sp_break(enabled, threshold);

			Invalidate();
			break;
		}

		case '[':
		{
			uint8 threshold = nes::cpu::debug_stack_sp_break_threshold();

			if (threshold > 0x00) {
				threshold--;
			}

			nes::cpu::debug_set_stack_sp_break(nes::cpu::debug_stack_sp_break_enabled(), threshold);

			Invalidate();
			break;
		}

		case ']':
		{
			uint8 threshold = nes::cpu::debug_stack_sp_break_threshold();

			if (threshold < 0xff) {
				threshold++;
			}

			nes::cpu::debug_set_stack_sp_break(nes::cpu::debug_stack_sp_break_enabled(), threshold);

			Invalidate();
			break;
		}

		case 's':
		case 'S':
			nes::cpu::debug_set_stack_wrap_break(!nes::cpu::debug_stack_wrap_break_enabled());

			Invalidate();
			break;

		case 'r':
		case 'R':
			CaptureStackSnapshot();

			if (fFollowStackPointer) {
				fHasSelectedAddress = true;
				fSelectedAddress = DisplayStackPointerAddress();
			}

			Invalidate();
			break;

		case 'c':
		case 'C':
			ClearStackHistory();

			Invalidate();
			break;

		default:
			BView::KeyDown(bytes, numBytes);
			break;
	}
}


// -----------------------------------------------------------------------------
// StackView::MouseDown
//
// Selects a stack byte for inspection. Clicking the currently selected byte
// again clears the selection.
//
// Manual selection disables Follow-SP mode and returns the bottom area to the
// selected-byte inspector.
//
// Parameters:
//   where - Mouse position in view coordinates.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::MouseDown (BPoint where)
{
	MakeFocus(true);

	if (!HasROMLoaded()) {
		return;
	}

	uint16 address = 0x100;

	if (!AddressForPoint(where, address)) {
		return;
	}

	fFollowStackPointer = false;
	fShowStackHistory = false;
	fShowPossibleCallStack = false;

	if (fHasSelectedAddress && (fSelectedAddress == address)) {
		fHasSelectedAddress = false;
		fSelectedAddress = 0x1ff;
	} else {
		fHasSelectedAddress = true;
		fSelectedAddress = address;
	}

	Invalidate();
}


// -----------------------------------------------------------------------------
// StackView::Pulse
//
// Periodically refreshes the CPU Stack debugger.
//
// ROM load/unload transitions reset all run-specific debugger state. During
// normal execution, the stack snapshot, stack activity history, heuristic call
// candidates, tracked execution stack, and recent-interrupt information are
// updated.
//
// When Follow-SP is enabled, the selected stack address follows the captured
// stack pointer from the same debugger snapshot.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::Pulse()
{
	const bool romLoaded = HasROMLoaded();

	/*
	 * ROM was unloaded.
	 */
	if (!romLoaded) {
		if (fHadROMLoaded) {
			ResetDebuggerState();

			fHadROMLoaded = false;

			Invalidate();
		}

		return;
	}

	/*
	 * A ROM has just become available.
	 *
	 * Start with completely clean run-specific debugger state before taking
	 * the first stack snapshot for the new cartridge.
	 */
	if (!fHadROMLoaded) {
		ResetDebuggerState();
		
		fHadROMLoaded = true;

		CaptureStackSnapshot();

		if (fFollowStackPointer) {
			fHasSelectedAddress = true;
			fSelectedAddress = DisplayStackPointerAddress();
		}

		Invalidate();

		return;
	}

	/*
	 * Normal debugger refresh.
	 */
	CaptureStackSnapshot();

	/*
	 * Keep the most recently observed interrupt visible for several StackView
	 * refreshes after it has already returned.
	 *
	 * A newly observed interrupt resets age to
	 * kRecentInterruptHoldFrames inside RecordTrackedCallTransition().
	 */
	if (fRecentInterrupt.valid && fRecentInterrupt.age > 0) {
		fRecentInterrupt.age--;

		if (fRecentInterrupt.age == 0) {
			fRecentInterrupt.valid = false;
		}
	}

	if (fFollowStackPointer) {
		fHasSelectedAddress = true;
		fSelectedAddress = DisplayStackPointerAddress();
	}

	Invalidate();
}


// -----------------------------------------------------------------------------
// StackView::MessageReceived
//
// Receives asynchronous CPU trace snapshot replies from the main emulator
// window. All other messages are passed to the normal BView handler.
//
// Parameters:
//   message - Incoming view message.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::MessageReceived (BMessage *message)
{
	if (message->what == PretendoWindow::messages::DEBUG_CPU_TRACE_SNAPSHOT) {
		HandleTraceSnapshot(message);
		return;
	}

	BView::MessageReceived(message);
}


// -----------------------------------------------------------------------------
// StackView::DrawHeaderUI
//
// Draws the Stack debugger controls panel.
//
// The top rows summarize mouse and keyboard controls, including snapshot
// refresh, history clearing, navigation, and alternate stack views.
//
// The Break row displays the current SP-threshold BreakPoint configuration,
// its armed or hit state, and the stack-wrap BreakPoint state.
//
// Keyboard instructions are provided for toggling both BreakPoint types
// and adjusting the SP threshold.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::DrawHeaderUI()
{
	BRect panel(4.0f, 4.0f, Bounds().right - 4.0f, 84.0f);
	::DrawDebugPanel(this, panel, "Controls");

	SetFontSize(11.0f);

	font_height fh;
	GetFontHeight(&fh);

	const float lineH = ceilf(fh.ascent + fh.descent + fh.leading) + 1.0f;

	BFont normalFont;
	GetFont(&normalFont);

	BFont fixed(be_fixed_font);
	fixed.SetSize(11.0f);

	const float labelX = panel.left + 8.0f;
	const float valueX = labelX + 64.0f;
	float y = panel.top + 34.0f;

	auto drawLV = [&](const char *label, const char *value) {
		SetFont(&normalFont);
		SetHighColor(80, 80, 80);
		DrawString(label, BPoint(labelX, y));

		SetHighColor(35, 35, 35);
		DrawString(value, BPoint(valueX, y));

		y += lineH;
	};

	drawLV("Mouse:", "Click/clear   R refresh   C clear history");
	drawLV("Keys:", "Arrows move   F follow   G resume   H history   K calls   T tracked");

	/*
	 * Break row.
	 *
	 * Draw the label normally, then use the fixed-width font for the
	 * SP threshold indicator itself.
	 */
	SetFont(&normalFont);
	SetHighColor(80, 80, 80);
	DrawString("Break:", BPoint(labelX, y));

	const bool spBreakEnabled = nes::cpu::debug_stack_sp_break_enabled();
	const bool spBreakArmed = nes::cpu::debug_stack_sp_break_armed();
	const char *spBreakState = !spBreakEnabled ? "OFF" : (spBreakArmed ? "ARMED" : "HIT");

	BString spText;
	spText.SetToFormat("SP<=$%02X", nes::cpu::debug_stack_sp_break_threshold());

	SetFont(&fixed);
	SetHighColor(35, 35, 35);
	DrawString(spText.String(), BPoint(valueX, y));

	const float afterSP = valueX + fixed.StringWidth(spText.String());

	/*
	 * Return to the normal UI font for state and help text.
	 */
	SetFont(&normalFont);

	BString remainder;
	remainder.SetToFormat(" %s   B toggle SP   [ ] threshold   S wrap %s", spBreakState,
						nes::cpu::debug_stack_wrap_break_enabled() ? "ON" : "OFF");
	DrawString(remainder.String(), BPoint(afterSP, y));
	SetFont(&normalFont);
}


// -----------------------------------------------------------------------------
// StackView::DrawStackSummaryPanel
//
// Draws the stack summary panel.
//
// The left column shows the stack pointer represented by the current StackView
// snapshot and Follow-SP mode.
//
// The right column shows stack usage plus a priority status line:
//
//   1. The exact SP transition that caused an active stack breakpoint.
//   2. Stack warning, if one is active.
//   3. Peak observed stack depth otherwise.
//
// A latched stack breakpoint takes precedence over ordinary stack warnings
// so the reason for debugger suspension remains visible.
//
// For an SP-threshold breakpoint, the transition is displayed as:
//
//   Break: SP $ED -> $EC
//
// For a stack-wrap breakpoint:
//
//   Break: wrap $00 -> $FF
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::DrawStackSummaryPanel()
{
	BRect panel(4.0f, 88.0f, Bounds().right - 4.0f, 164.0f);
	::DrawDebugPanel(this, panel, "Stack Summary");

	SetFontSize(11.0f);

	font_height fh;
	GetFontHeight(&fh);

	const float lineH = ceilf(fh.ascent + fh.descent + fh.leading) + 1.0f;

	BFont prevFont;
	GetFont(&prevFont);

	BFont fixed(be_fixed_font);
	fixed.SetSize(11.0f);

	const uint8 sp = DisplayStackPointer();
	const uint16 spAddress = DisplayStackPointerAddress();
	const int32 usedBytes = 0xff - sp;
	const int32 freeBytes = sp + 1;

	const float leftLabelX = panel.left + 8.0f;
	const float leftValueX = leftLabelX + 72.0f;
	const float rightLabelX = panel.left + 230.0f;
	const float rightValueX = rightLabelX + 92.0f;

	float leftY = panel.top + 36.0f;
	float rightY = panel.top + 36.0f;

	BString s;

	auto drawLeftLV = [&](const char *label, const char *value, bool fixedValue) {
		SetFont(&prevFont);
		SetHighColor(80, 80, 80);
		DrawString(label, BPoint(leftLabelX, leftY));

		SetFont(fixedValue ? &fixed : &prevFont);
		SetHighColor(0, 0, 0);
		DrawString(value, BPoint(leftValueX, leftY));

		leftY += lineH;
	};

	auto drawRightLV = [&](const char *label, const char *value, bool fixedValue) {
		SetFont(&prevFont);
		SetHighColor(80, 80, 80);
		DrawString(label, BPoint(rightLabelX, rightY));

		SetFont(fixedValue ? &fixed : &prevFont);
		SetHighColor(0, 0, 0);
		DrawString(value, BPoint(rightValueX, rightY));

		rightY += lineH;
	};

	/*
	 * Left column.
	 */
	s.SetToFormat("$%02X", sp);
	drawLeftLV("SP:", s.String(), true);

	s.SetToFormat("$%04X", spAddress);
	drawLeftLV("SP Addr:", s.String(), true);
	drawLeftLV("Follow:", fFollowStackPointer ? "SP" : "off", false);

	/*
	 * Right column.
	 */
	s.SetToFormat("%ld", static_cast<long>(usedBytes));
	drawRightLV("Used:", s.String(), false);

	s.SetToFormat("%ld", static_cast<long>(freeBytes));
	drawRightLV("Free:", s.String(), false);

	/*
	 * Give a latched stack breakpoint priority over ordinary stack
	 * warnings.  The exact transition must remain visible while
	 * execution is suspended by the breakpoint.
	 */
	const nes::cpu::break_reason reason = nes::cpu::debug_breakpoint_hit()
			? nes::cpu::debug_break_reason() : nes::cpu::DEBUG_BREAK_NONE;

	if (reason == nes::cpu::DEBUG_BREAK_STACK_SP) {
		s.SetToFormat("$%02X -> $%02X", nes::cpu::debug_stack_break_old_s(),
				nes::cpu::debug_stack_break_new_s());

		drawRightLV("Break: SP", s.String(), true);

	} else if (reason == nes::cpu::DEBUG_BREAK_STACK_WRAP) {
		s.SetToFormat("$%02X -> $%02X", nes::cpu::debug_stack_break_old_s(),
				nes::cpu::debug_stack_break_new_s());

		drawRightLV("Break: wrap", s.String(), true);

	} else {
		const char *warning = StackWarningText();

		if (warning != nullptr) {
			drawRightLV("Warning:", warning, false);
		} else {
			s.SetToFormat("%u", static_cast<unsigned>(fPeakStackDepth));
			drawRightLV("Peak:", s.String(), false);
		}
	}

	SetFont(&prevFont);
}


// -----------------------------------------------------------------------------
// StackView::DrawStackGrid
//
// Draws the 16x16 stack byte grid. The stack is displayed with high addresses
// at the top and low addresses at the bottom so the downward-growing stack is
// visually intuitive.
//
// Used stack bytes receive a subtle background tint. The current stack pointer,
// changed bytes, and selected byte receive stronger overlays.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::DrawStackGrid()
{
	BRect panel(4.0f, 174.0f, Bounds().right - 4.0f, 448.0f);
	::DrawDebugPanel(this, panel, "Stack Page $0100-$01FF");

	BFont prevFont;
	GetFont(&prevFont);

	BFont fixed(be_fixed_font);
	fixed.SetSize(11.0f);
	SetFont(&fixed);

	const float rowLabelX = panel.left + 10.0f;
	const float firstCellX = panel.left + 52.0f;
	const float firstCellY = panel.top + 54.0f;

	const float cellW = 27.0f;
	const float cellH = 14.0f;

	BString s;

	SetHighColor(80, 80, 80);

	for (int32 col = 0; col < 16; col++) {
		s.SetToFormat("%X", static_cast<unsigned>(col));
		DrawString(s.String(), BPoint(firstCellX + col * cellW + 6.0f, panel.top + 36.0f));
	}

	const uint16 spAddress = DisplayStackPointerAddress();

	for (int32 row = 0; row < 16; row++) {
		const uint16 rowBase = static_cast<uint16>(0x1f0 - row * 16);
		const float rowY = firstCellY + row * cellH;

		s.SetToFormat("$%04X", rowBase);

		SetHighColor(80, 80, 80);
		DrawString(s.String(), BPoint(rowLabelX - 4.0f, rowY));

		for (int32 col = 0; col < 16; col++) {
			const uint16 address = static_cast<uint16>(rowBase + col);
			const uint8 index = static_cast<uint8>(address & 0xff);
			const uint8 value = fBytes[index];

			const float x = firstCellX + col * cellW;
			const float y = rowY;

			BRect cellRect(x - 2.0f, y - 11.0f, x + cellW - 4.0f, y + 3.0f);
			const bool selected = (fHasSelectedAddress) && (fSelectedAddress == address);
			const bool spCell = (address == spAddress);
			const bool usedStackArea = (address > spAddress);

			if (usedStackArea) {
				SetHighColor(238, 238, 238);
				FillRect(cellRect);
			}

			if (fChanged[index]) {
				SetHighColor(255, 245, 170);
				FillRect(cellRect);
			}

			if (spCell) {
				SetHighColor(215, 245, 215);
				FillRect(cellRect);

				SetHighColor(60, 150, 60);
				StrokeRect(cellRect);
			}

			if (selected) {
				if (spCell) {
					SetHighColor(205, 230, 245);
				} else {
					SetHighColor(190, 215, 245);
				}

				FillRect(cellRect);

				SetHighColor(70, 120, 180);
				StrokeRect(cellRect);
			}

			SetHighColor(0, 0, 0);

			s.SetToFormat("%02X", value);
			DrawString(s.String(), BPoint(x, y));
		}

		if (spAddress >= rowBase && spAddress <= static_cast<uint16>(rowBase + 15)) {
			SetHighColor(40, 130, 40);
			DrawString("SP", BPoint(firstCellX + 16.0f * cellW + 4.0f,rowY));
		}
	}

	SetFont(&prevFont);
}


// -----------------------------------------------------------------------------
// StackView::DrawSelectedBytePanel
//
// Draws the selected-byte inspector.
//
// The selected stack byte is read from the current StackView snapshot. Stack-
// pointer-relative state is also derived from the displayed snapshot SP so the
// inspector remains internally consistent while updates are frozen.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::DrawSelectedBytePanel()
{
	BRect panel(4.0f, 458.0f, Bounds().right - 4.0f, Bounds().bottom - 8.0f);
	::DrawDebugPanel(this, panel, "Selected Stack Byte");

	SetFontSize(11.0f);

	font_height fh;
	GetFontHeight(&fh);

	const float lineH = ceilf(fh.ascent + fh.descent + fh.leading) + 3.0f;

	BFont prevFont;
	GetFont(&prevFont);

	BFont fixed(be_fixed_font);
	fixed.SetSize(11.0f);

	const float labelX = panel.left + 10.0f;
	const float valueX = labelX + 92.0f;
	const float col2X = panel.left + 260.0f;
	const float col2ValueX = col2X + 80.0f;
	float y = panel.top + 36.0f;

	auto drawLV = [&](const char *label, const char *value, bool fixedValue, float lx, float vx) {
		SetFont(&prevFont);
		SetHighColor(80, 80, 80);
		DrawString(label, BPoint(lx, y));
		
		SetFont(fixedValue ? &fixed : &prevFont);
		SetHighColor(0, 0, 0);
		DrawString(value, BPoint(vx, y));
	};

	if (!fHasSelectedAddress) {
		SetFont(&prevFont);
		SetHighColor(90, 90, 90);
		DrawString("Click a stack byte to inspect it.", BPoint(labelX, y));

		return;
	}

	const uint16 address = fSelectedAddress;
	const uint8 index = static_cast<uint8>(address & 0xff);
	const uint8 value = fBytes[index];
	const uint16 spAddress = DisplayStackPointerAddress();

	BString s;
	s.SetToFormat("$%04X", address);
	drawLV("Address:", s.String(), true, labelX, valueX);

	s.SetToFormat("$%02X", value);
	drawLV("Hex:", s.String(), true, col2X, col2ValueX);

	y += lineH;

	s.SetToFormat("%u", static_cast<unsigned>(value));
	drawLV("Unsigned:", s.String(), false, labelX, valueX);

	const int32 signedValue = static_cast<int32>(static_cast<int8>(value));
	s.SetToFormat("%ld", static_cast<long>(signedValue));
	drawLV("Signed:", s.String(), false, col2X, col2ValueX);

	y += lineH;

	BString binary;

	for (int32 bit = 7; bit >= 0; bit--) {
		binary << (((value >> bit) & 0x01) ? "1" : "0");

		if (bit == 4) {
			binary << " ";
		}
	}

	drawLV("Binary:", binary.String(), true, labelX, valueX);
	drawLV("State:", fChanged[index] ? "changed" : "unchanged", false, col2X, col2ValueX);

	y += lineH;

	if (address == spAddress) {
		drawLV("SP:", "current stack pointer", false, labelX, valueX);
	} else if (address > spAddress) {
		drawLV("SP:", "used stack area", false, labelX, valueX);
	} else {
		drawLV("SP:", "free stack area", false, labelX, valueX);
	}

	SetFont(&prevFont);
}


// -----------------------------------------------------------------------------
// StackView::DrawStackHistoryPanel
//
// Draws recent instruction-aware CPU stack activity, including ordinary
// stack instructions and recognized BRK/IRQ/NMI interrupt frames.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::DrawStackHistoryPanel()
{
	BRect panel(4.0f, 458.0f, Bounds().right - 4.0f, Bounds().bottom - 8.0f);
	::DrawDebugPanel(this, panel, "Recent Stack Activity");

	BFont previousFont;
	GetFont(&previousFont);

	BFont fixed(be_fixed_font);
	fixed.SetSize(11.0f);
	SetFont(&fixed);

	font_height fh;
	GetFontHeight(&fh);

	const float lineH = ceilf(fh.ascent + fh.descent + fh.leading) + 2.0f;

	const float x = panel.left + 10.0f;
	float y = panel.top + 35.0f;

	if (fStackHistoryCount <= 0) {
		SetHighColor(90, 90, 90);
		DrawString("No stack activity captured yet.", BPoint(x, y));

		SetHighColor(100, 100, 100);
		DrawString("H: selected-byte panel   C: clear history", BPoint(panel.left + 10.0f, panel.bottom - 10.0f));

		SetFont(&previousFont);
		return;
	}

	const int32 linesToDraw = (fStackHistoryCount < kVisibleBottomPanelLines) ? fStackHistoryCount
																			  : kVisibleBottomPanelLines;

	for (int32 line = 0; line < linesToDraw; line++) {
		int32 index = (fStackHistoryNext - 1 - line);

		while (index < 0) {
			index += kStackHistoryCapacity;
		}

		index %= kStackHistoryCapacity;

		const stack_activity_t &activity = fStackHistory[index];

		BString operation;
		BString detail;
		BString text;

		switch (activity.type) {
			case STACK_ACTIVITY_PHA:
				operation.SetTo("PHA");
				detail.SetToFormat("A=$%02X -> $%04X", activity.value, activity.firstAddress);

				SetHighColor(45, 95, 150);
				break;

			case STACK_ACTIVITY_PHP:
				operation.SetTo("PHP");
				detail.SetToFormat("P=$%02X -> $%04X", activity.value, activity.firstAddress);

				SetHighColor(45, 95, 150);
				break;

			case STACK_ACTIVITY_PLA:
				operation.SetTo("PLA");
				detail.SetToFormat("$%04X -> A=$%02X", activity.firstAddress, activity.resultA);

				SetHighColor(55, 125, 65);
				break;

			case STACK_ACTIVITY_PLP:
				operation.SetTo("PLP");
				detail.SetToFormat("$%04X -> P=$%02X", activity.firstAddress, activity.resultP);

				SetHighColor(55, 125, 65);
				break;

			case STACK_ACTIVITY_JSR:
				operation.SetTo("JSR");
				detail.SetToFormat("$%04X -> $%04X", activity.instructionAddress, activity.targetAddress);

				SetHighColor(55, 85, 155);
				break;

			case STACK_ACTIVITY_RTS:
				operation.SetTo("RTS");
				detail.SetToFormat("resume $%04X", activity.resumeAddress);

				SetHighColor(55, 125, 65);
				break;

			case STACK_ACTIVITY_RTI:
				operation.SetTo("RTI");
				detail.SetToFormat("resume $%04X  P=$%02X", activity.resumeAddress, activity.resultP);

				SetHighColor(120, 80, 145);
				break;

			case STACK_ACTIVITY_NMI:
				operation.SetTo("NMI");
				detail.SetToFormat("handler $%04X  stack $%04X-$%04X", activity.resumeAddress, 
									activity.firstAddress, activity.lastAddress);

				SetHighColor(145, 70, 145);
				break;

			case STACK_ACTIVITY_IRQ:
				operation.SetTo("IRQ");
				detail.SetToFormat("handler $%04X  stack $%04X-$%04X", activity.resumeAddress,
									activity.firstAddress, activity.lastAddress);

				SetHighColor(160, 85, 45);
				break;

			case STACK_ACTIVITY_BRK:
				operation.SetTo("BRK");
				detail.SetToFormat("$%04X -> handler $%04X", activity.instructionAddress, activity.resumeAddress);

				SetHighColor(180, 55, 45);
				break;

			case STACK_ACTIVITY_PUSH:
				if (activity.count == 1) {
					operation.SetTo("PUSH");
					detail.SetToFormat("$%04X = $%02X", activity.firstAddress, activity.value);
				} else {
					operation.SetToFormat("PUSH x%u", static_cast<unsigned>(activity.count));
					detail.SetToFormat("$%04X-$%04X", activity.firstAddress, activity.lastAddress);
				}

				SetHighColor(45, 95, 150);
				break;

			case STACK_ACTIVITY_POP:
				if (activity.count == 1) {
					operation.SetTo("POP");
					detail.SetToFormat("$%04X", activity.firstAddress);
				} else {
					operation.SetToFormat("POP x%u", static_cast<unsigned>(activity.count));
					detail.SetToFormat("$%04X-$%04X", activity.firstAddress, activity.lastAddress);
				}

				SetHighColor(55, 125, 65);
				break;

			case STACK_ACTIVITY_WRAP_DOWN:
				operation.SetTo("WRAP DN");
				detail.SetTo("stack pointer wrapped");

				SetHighColor(180, 45, 35);
				break;

			case STACK_ACTIVITY_WRAP_UP:
				operation.SetTo("WRAP UP");
				detail.SetTo("stack pointer wrapped");

				SetHighColor(180, 45, 35);
				break;

			default:
				operation.SetTo("UNKNOWN");
				detail.SetTo("-");

				SetHighColor(90, 90, 90);
				break;
		}

		text.SetToFormat("#%5llu  %-8s  %-37s  SP $%02X->$%02X", static_cast<unsigned long long>(activity.sequence),
						operation.String(), detail.String(), activity.oldSP, activity.newSP);
		DrawString(text.String(), BPoint(x, y));

		y += lineH;
	}

	SetHighColor(100, 100, 100);
	DrawString("H: selected-byte panel   C: clear history", BPoint(panel.left + 10.0f, panel.bottom - 10.0f));

	SetFont(&previousFont);
}


// -----------------------------------------------------------------------------
// StackView::DrawPossibleCallStackPanel
//
// Draws heuristic JSR return-address candidates retained with the current
// StackView snapshot.
//
// Candidate reconstruction occurs during CaptureStackSnapshot(), while the
// captured stack bytes and current CPU memory mapping belong to the same
// debugger refresh. Drawing therefore performs no live memory interpretation,
// keeping the panel stable while StackView is frozen.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::DrawPossibleCallStackPanel()
{
	BRect panel(4.0f, 458.0f, Bounds().right - 4.0f, Bounds().bottom - 8.0f);
	::DrawDebugPanel(this, panel, "Possible Call Stack");

	BFont prevFont;
	GetFont(&prevFont);

	BFont fixed(be_fixed_font);
	fixed.SetSize(11.0f);
	SetFont(&fixed);

	font_height fh;
	GetFontHeight(&fh);

	const float lineH = ceilf(fh.ascent + fh.descent + fh.leading) + 2.0f;
	const float x = panel.left + 10.0f;
	float y = panel.top + 35.0f;

	if (fCallStackCandidateCount <= 0) {
		SetFont(&prevFont);
		SetHighColor(90, 90, 90);
		DrawString("No plausible JSR return addresses found.", BPoint(x, y));

		y += lineH;

		SetHighColor(120, 120, 120);
		DrawString("Results are heuristic and depend on the current stack snapshot.", BPoint(x, y));

		SetHighColor(100, 100, 100);
		DrawString("K: selected-byte panel   H: stack history", BPoint(panel.left + 10.0f, panel.bottom - 8.0f));

		SetFont(&prevFont);
		return;
	}

	const int32 linesToDraw = (fCallStackCandidateCount < kVisibleBottomPanelLines)
							? fCallStackCandidateCount : kVisibleBottomPanelLines;

	for (int32 i = 0; i < linesToDraw; i++) {
		const call_stack_candidate_t &candidate = fCallStackCandidates[i];
		const char *confidenceText = (candidate.confidence == CALL_STACK_CONFIDENCE_HIGH) ? "HIGH" : "MED";

		if (candidate.confidence == CALL_STACK_CONFIDENCE_HIGH) {
			SetHighColor(45, 120, 65);
		} else {
			SetHighColor(150, 105, 30);
		}

		BString text;
		text.SetToFormat("$%04X-$%04X  raw $%04X  resume $%04X   JSR $%04X  %s", candidate.lowByteAddress,
						  candidate.highByteAddress, candidate.rawReturnAddress, candidate.resumeAddress,
						  candidate.callSiteAddress,
						  confidenceText);
			DrawString(text.String(), BPoint(x, y));

		y += lineH;
	}

	SetFont(&prevFont);
	SetHighColor(100, 100, 100);
	DrawString("K: selected-byte panel   H: stack history", BPoint(panel.left + 10.0f, panel.bottom - 8.0f));
}


// -----------------------------------------------------------------------------
// StackView::DrawTrackedCallStackPanel
//
// Draws the debugger-maintained active execution stack.
//
// The panel includes ordinary JSR subroutine frames together with active IRQ,
// NMI, and BRK interrupt frames. Frames are shown oldest/root-most first, with
// the newest/top-most active frame at the bottom of the visible list.
//
// Each frame type has its own semantic colour. The current top frame is drawn
// with stronger emphasis while retaining its frame-type colour.
//
// A dedicated status row immediately below the panel title shows the most
// recently observed interrupt. This row remains present even when there is no
// retained interrupt so the recent-interrupt state is always visible and easy
// to verify.
//
// If chronological trace continuity has been lost, the panel distinguishes
// an incomplete tracked execution stack from an empty tracked execution stack.
// The footer identifies partially reconstructed execution stacks so missing
// history is not mistaken for a complete record of active frames.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::DrawTrackedCallStackPanel()
{
	BRect panel(4.0f, 458.0f, Bounds().right - 4.0f, Bounds().bottom - 8.0f);
	::DrawDebugPanel(this, panel, "Tracked Execution Stack");

	BFont prevFont;
	GetFont(&prevFont);

	BFont fixed(be_fixed_font);
	fixed.SetSize(11.0f);
	SetFont(&fixed);

	font_height fh;
	GetFontHeight(&fh);

	const float lineH = ceilf(fh.ascent + fh.descent + fh.leading) + 2.0f;
	const float x = panel.left + 10.0f;
	float y = panel.top + 35.0f;

	/*
	 * Always-visible recent-interrupt status.
	 */
	if (fRecentInterrupt.valid) {
		const char *interruptName = "NMI";

		switch (fRecentInterrupt.type) {
			case TRACKED_CALL_FRAME_IRQ:
				interruptName = "IRQ";

				SetHighColor(155, 85, 45);
				break;

			case TRACKED_CALL_FRAME_NMI:
				interruptName = "NMI";

				SetHighColor(125, 65, 155);
				break;

			case TRACKED_CALL_FRAME_BRK:
				interruptName = "BRK";

				SetHighColor(175, 55, 55);
				break;

			default:
				interruptName = "?";

				SetHighColor(90, 90, 90);
				break;
		}

		BString recentText;

		recentText.SetToFormat(
			"Recent interrupt: %s $%04X -> $%04X",
			interruptName,
			fRecentInterrupt.sourceAddress,
			fRecentInterrupt.targetAddress);

		DrawString(recentText.String(), BPoint(x, y));
	} else {
		SetHighColor(115, 115, 115);
		DrawString("Recent interrupt: none", BPoint(x, y));
	}

	y += lineH + 3.0f;

	/*
	 * Active tracked execution frames.
	 *
	 * Distinguish an incomplete execution history from a tracked
	 * execution stack containing no active frames.
	 */
	if (fTrackedCallStackCount <= 0) {
		if (fTraceTrackingIncomplete) {
			SetHighColor(170, 100, 30);
			DrawString("No confirmed active frames (incomplete trace).",
				BPoint(x, y));
		} else {
			SetHighColor(90, 90, 90);
			DrawString("No active tracked calls or interrupts.",
				BPoint(x, y));
		}
	} else {
		/*
		 * One panel line is now permanently occupied by the recent-
		 * interrupt status, so reserve one fewer line for frames.
		 */
		const int32 visibleFrameLines = kVisibleBottomPanelLines > 1
			? kVisibleBottomPanelLines - 1 : 1;

		int32 firstIndex = 0;

		if (fTrackedCallStackCount > visibleFrameLines) {
			firstIndex = fTrackedCallStackCount - visibleFrameLines;
		}

		const int32 linesToDraw = fTrackedCallStackCount - firstIndex;

		for (int32 row = 0; row < linesToDraw; row++) {
			const int32 index = firstIndex + row;
			const tracked_call_frame_t &frame = fTrackedCallStack[index];
			const bool isTopFrame = index == (fTrackedCallStackCount - 1);
			const char *frameName = "JSR";

			uint8 red = 55;
			uint8 green = 95;
			uint8 blue = 165;

			switch (frame.type) {
				case TRACKED_CALL_FRAME_JSR:
					frameName = "JSR";

					red = 55;
					green = 95;
					blue = 165;
					break;

				case TRACKED_CALL_FRAME_IRQ:
					frameName = "IRQ";

					red = 155;
					green = 85;
					blue = 45;
					break;

				case TRACKED_CALL_FRAME_NMI:
					frameName = "NMI";

					red = 125;
					green = 65;
					blue = 155;
					break;

				case TRACKED_CALL_FRAME_BRK:
					frameName = "BRK";

					red = 175;
					green = 55;
					blue = 55;
					break;
			}

			/*
			 * Brighten the current top frame while preserving its
			 * semantic frame-type colour.
			 */
			if (isTopFrame) {
				red = static_cast<uint8>(red < 220 ? red + 25 : 255);
				green = static_cast<uint8>(green < 220 ? green + 25 : 255);
				blue = static_cast<uint8>(blue < 220 ? blue + 25 : 255);
			}

			SetHighColor(red, green, blue);

			BString text;

			if (frame.type == TRACKED_CALL_FRAME_JSR
				|| frame.type == TRACKED_CALL_FRAME_BRK) {
				text.SetToFormat(
					"%c%02ld  %s $%04X -> $%04X  return $%04X  S:$%02X->$%02X",
					isTopFrame ? '>' : ' ',
					static_cast<long>(index),
					frameName,
					frame.callSiteAddress,
					frame.targetAddress,
					frame.resumeAddress,
					frame.stackPointerBeforeCall,
					frame.stackPointerAfterCall);
			} else {
				text.SetToFormat(
					"%c%02ld  %s $%04X -> $%04X  S:$%02X->$%02X",
					isTopFrame ? '>' : ' ',
					static_cast<long>(index),
					frameName,
					frame.callSiteAddress,
					frame.targetAddress,
					frame.stackPointerBeforeCall,
					frame.stackPointerAfterCall);
			}

			DrawString(text.String(), BPoint(x, y));

			y += lineH;
		}
	}

	SetFont(&prevFont);

	SetHighColor(100, 100, 100);

	/*
	 * Identify partially reconstructed execution stacks without
	 * changing the active tracked frame count.
	 */
	BString footer;

	footer.SetToFormat(
		"Active:%ld%s   T selected   K possible   H history",
		static_cast<long>(fTrackedCallStackCount),
		fTraceTrackingIncomplete ? " (partial)" : "");

	DrawString(footer.String(), BPoint(panel.left + 10.0f, panel.bottom - 8.0f));
}


// -----------------------------------------------------------------------------
// StackView::DrawNoROMMessage
//
// Draws the no-ROM empty state.
//
// Parameters:
//   panel - Panel bounds.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::DrawNoROMMessage (BRect panel)
{
	BFont prevFont;
	GetFont(&prevFont);

	BFont font = prevFont;
	font.SetSize(12.0f);
	SetFont(&font);

	const char *title = "No ROM loaded";
	const char *detail = "Load a cartridge to inspect the CPU stack.";

	font_height fh;
	GetFontHeight(&fh);

	const float centerX = panel.left + panel.Width() * 0.5f;
	const float centerY = panel.top + panel.Height() * 0.5f;

	SetHighColor(80, 80, 80);
	DrawString(title, BPoint(centerX - StringWidth(title) * 0.5f, centerY - 8.0f));

	SetHighColor(120, 120, 120);
	DrawString(detail, BPoint(centerX - StringWidth(detail) * 0.5f, centerY + fh.ascent + 8.0f));

	SetFont(&prevFont);
}


// -----------------------------------------------------------------------------
// StackView::CaptureStackSnapshot
//
// Captures all 256 stack-page bytes together with the current CPU stack pointer.
//
// Instruction-aware stack history is updated asynchronously using a
// synchronized CPU trace snapshot requested from the main emulator
// window. Observed execution-epoch restarts are handled when the
// snapshot reply is received.
//
// The captured S value belongs to the same debugger refresh as fBytes[] and is
// subsequently used for SP highlighting, used/free calculations, selection,
// warnings, and heuristic call-stack scanning.
//
// The function also records changed bytes, rebuilds the retained heuristic call
// stack, updates stack high-water information, requests instruction-aware stack
// history, and maintains stack-wrap warnings.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::CaptureStackSnapshot()
{
	static const uint8 kChangeHoldFrames = 8;
	static const uint8 kWrapWarningHoldFrames = 60;

	/*
	 * Remember whether a valid snapshot existed before this capture.
	 *
	 * This is used for change highlighting. The first snapshot of a cartridge
	 * or CPU execution epoch establishes the baseline and must not appear as
	 * though all 256 stack bytes changed at once.
	 */
	const bool hadSnapshot = fHaveSnapshot;
	const uint8 currentSP = StackPointer();

	/*
	 * Capture the SP represented by this stack-page snapshot.
	 */
	fSnapshotStackPointer = currentSP;
	UpdateStackHighWater(currentSP);

	/*
	 * Preserve the previous snapshot before reading the new stack page.
	 */
	for (uint32 i = 0; i < 0x100; i++) {
		fPreviousBytes[i] = fBytes[i];
	}

	/*
	 * Capture the complete CPU stack page.
	 */
	for (uint32 i = 0; i < 0x100; i++) {
		const uint16 address = static_cast<uint16>(0x100 + i);
		const uint8 value = nes::bus::debug_read_memory(address);

		fBytes[i] = value;

		/*
		 * The first snapshot establishes the baseline. Do not report
		 * differences against uninitialized or previous-run contents.
		 */
		if (!hadSnapshot) {
			fChangeAge[i] = 0;
			fChanged[i] = false;

			continue;
		}

		if (fPreviousBytes[i] != fBytes[i]) {
			fChangeAge[i] = kChangeHoldFrames;
		} else if (fChangeAge[i] > 0) {
			fChangeAge[i]--;
		}

		fChanged[i] = fChangeAge[i] > 0;
	}

	/*
	 * The stack bytes and captured S register now form a valid snapshot.
	 *
	 * Set this before building the possible-call-stack list so
	 * DisplayStackPointer() resolves to fSnapshotStackPointer rather than
	 * sampling the live CPU again.
	 */
	fHaveSnapshot = true;

	/*
	 * Reconstruct possible JSR return-address candidates now, while the
	 * captured stack bytes and current CPU memory mapping belong to the same
	 * debugger refresh.
	 *
	 * The resulting candidates are retained with the snapshot so redraws do
	 * not reinterpret the same stack bytes through a later mapper state.
	 */
	fCallStackCandidateCount = BuildPossibleCallStack(fCallStackCandidates, kCallStackCandidateCapacity);

	/*
	 * Request a synchronized chronological CPU trace snapshot for
	 * instruction and interrupt stack activity tracking.
	 */
	RequestTraceSnapshot();

	/*
	 * Detect stack-pointer wrapping.
	 *
	 * A normal stack operation changes S only by a small amount. A raw
	 * difference greater than half the 8-bit range indicates that S crossed
	 * the $00/$FF boundary.
	 */
	if (fHasPreviousStackPointer) {
		const int32 rawDelta = static_cast<int32>(currentSP) - static_cast<int32>(fPreviousStackPointer);

		if (rawDelta < -128 || rawDelta > 128) {
			fStackWrapDetected = true;
		}
	}

	if (fStackWrapDetected) {
		fStackWrapWarningAge = kWrapWarningHoldFrames;
		fStackWrapDetected = false;
	} else if (fStackWrapWarningAge > 0) {
		fStackWrapWarningAge--;
	}

	fPreviousStackPointer = currentSP;
	fHasPreviousStackPointer = true;
}


// -----------------------------------------------------------------------------
// StackView::ResetDebuggerState
//
// Clears all StackView state that belongs to a particular cartridge or CPU
// execution run.
//
// User-selected view preferences such as Follow-SP, history-panel,
// possible-call-stack, and tracked-execution-stack modes are preserved.
//
// Snapshot contents, selection, changed-byte state, stack-history data,
// high-water statistics, warnings, trace-processing cursors, retained heuristic
// call-stack candidates, tracked execution frames, and recent-interrupt state
// are reset.
//
// Trace continuity and incomplete-tracking state are reset so the next
// observation can establish a new chronological baseline.
//
// Outstanding asynchronous CPU trace snapshot requests are invalidated so
// obsolete replies cannot restore execution history belonging to an earlier
// debugger state.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::ResetDebuggerState()
{
	/*
	 * Reject any outstanding trace snapshot belonging to the
	 * previous debugger state.
	 */
	ResetTraceSnapshotState();

	fHaveSnapshot = false;
	fSnapshotStackPointer = 0xff;

	for (uint32 i = 0; i < 0x100; i++) {
		fBytes[i] = 0;
		fPreviousBytes[i] = 0;
		fChangeAge[i] = 0;
		fChanged[i] = false;
	}

	fHasPreviousStackPointer = false;
	fPreviousStackPointer = 0xff;

	fHaveStackHighWater = false;
	fStackBaselinePointer = 0xff;
	fLowestStackPointer = 0xff;
	fPeakStackDepth = 0;

	fStackWrapDetected = false;
	fStackWrapWarningAge = 0;

	for (int32 i = 0; i < kStackHistoryCapacity; i++) {
		fStackHistory[i] = stack_activity_t();
	}

	fStackHistoryCount = 0;
	fStackHistoryNext = 0;
	fStackActivitySequence = 0;

	for (int32 i = 0; i < kCallStackCandidateCapacity; i++) {
		fCallStackCandidates[i] = call_stack_candidate_t();
	}

	fCallStackCandidateCount = 0;
	ClearTrackedCallStack();
	fRecentInterrupt = recent_interrupt_info_t();

	fHasSelectedAddress = false;
	fSelectedAddress = 0x1ff;

	fHaveTraceCursor = false;
	fNextTraceCycle = 0;
	fTraceTrackingIncomplete = false;
}


// -----------------------------------------------------------------------------
// StackView::ClearStackHistory
//
// Clears all recorded stack activity and remembered wrap warnings.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::ClearStackHistory()
{
	for (int32 i = 0; i < kStackHistoryCapacity; i++) {
		fStackHistory[i] = stack_activity_t();
	}

	fStackHistoryCount = 0;
	fStackHistoryNext = 0;
	fStackActivitySequence = 0;

	fStackWrapDetected = false;
	fStackWrapWarningAge = 0;
}


// -----------------------------------------------------------------------------
// StackView::ClearTrackedCallStack
//
// Clears the debugger-maintained active execution stack.
//
// The tracked execution stack contains subroutine and interrupt nesting observed
// during the current CPU execution epoch. It is rebuilt naturally as subsequent
// JSR/RTS and IRQ/NMI/BRK/RTI trace transitions are processed.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::ClearTrackedCallStack()
{
	for (int32 i = 0; i < kTrackedCallStackCapacity; i++) {
		fTrackedCallStack[i] = tracked_call_frame_t();
	}

	fTrackedCallStackCount = 0;
	fTrackedCallSequence = 0;
}


// -----------------------------------------------------------------------------
// StackView::BuildPossibleCallStack
//
// Scans adjacent byte pairs in the currently used stack area for plausible
// 6502 JSR return addresses.
//
// The used stack range is determined from the stack pointer represented by the
// current StackView snapshot. This keeps call-stack reconstruction consistent
// with frozen stack bytes.
//
// A 6502 JSR pushes the address of the final byte of the JSR instruction.
// The low byte appears at the lower stack address and the high byte appears at
// the next higher stack address. RTS restores this value and then increments
// it, so execution resumes at rawReturnAddress + 1.
//
// Candidates are accepted only when the reconstructed call-site address
// contains a JSR opcode ($20). A candidate is assigned high confidence when
// that call-site address also appears in the retained execution trace.
//
// This remains heuristic: ordinary stack data can coincidentally resemble a
// valid return address.
//
// Parameters:
//   candidates - Receives reconstructed call-stack candidates.
//   capacity   - Maximum number of candidates that may be written.
//
// Returns:
//   Number of candidates written.
// -----------------------------------------------------------------------------
int32
StackView::BuildPossibleCallStack (call_stack_candidate_t *candidates, int32 capacity) const
{
	if (!candidates || capacity <= 0) {
		return 0;
	}

	const uint8 sp = DisplayStackPointer();

	/*
	 * Addresses above the displayed stack pointer are the currently used
	 * portion of the downward-growing 6502 stack represented by fBytes[].
	 */
	const uint16 firstUsedAddress = static_cast<uint16>(0x100 + sp + 1);
	int32 candidateCount = 0;

	/*
	 * A candidate requires two adjacent bytes, so the lower address may be
	 * no greater than $01FE.
	 */
	for (uint16 lowAddress = firstUsedAddress; lowAddress <= 0x1fe && candidateCount < capacity; lowAddress++) {
		const uint16 highAddress = static_cast<uint16>(lowAddress + 1);
		const uint8 lowIndex = static_cast<uint8>(lowAddress & 0xff);
		const uint8 highIndex = static_cast<uint8>(highAddress & 0xff);
		const uint16 rawReturnAddress = static_cast<uint16>(fBytes[lowIndex] 
										| (static_cast<uint16>(fBytes[highIndex]) << 8));

		/*
		 * raw $FFFF would wrap the resume address to $0000. It is not a
		 * useful normal JSR candidate.
		 */
		if (rawReturnAddress == 0xffff) {
			continue;
		}

		/*
		 * The stacked value is the address of the final operand byte of the
		 * three-byte JSR instruction. The opcode is two bytes earlier.
		 */
		if (rawReturnAddress < 2) {
			continue;
		}

		const uint16 callSiteAddress = static_cast<uint16>(rawReturnAddress - 2);
		const uint8 opcode = nes::bus::debug_read_memory(callSiteAddress);

		if (opcode != 0x20) {
			continue;
		}

		call_stack_candidate_t &candidate = candidates[candidateCount];
		candidate.lowByteAddress = lowAddress;
		candidate.highByteAddress = highAddress;
		candidate.rawReturnAddress = rawReturnAddress;
		candidate.resumeAddress = static_cast<uint16>(rawReturnAddress + 1);
		candidate.callSiteAddress = callSiteAddress;

		candidate.confidence = nes::cpu::debug_instruction_was_executed(callSiteAddress) 
							 ? CALL_STACK_CONFIDENCE_HIGH : CALL_STACK_CONFIDENCE_MEDIUM;

		candidateCount++;
	}

	return candidateCount;
}


// -----------------------------------------------------------------------------
// StackView::RecordTrackedCallTransition
//
// Updates the debugger-maintained active execution stack using two consecutive
// chronological CPU trace entries.
//
// Hardware RESET, NMI, and IRQ sequences are identified using the recorded
// execution metadata before interpreting captured opcode bytes.
//
// RESET invalidates previously tracked active execution frames and recent
// interrupt information. It does not create a returnable interrupt frame.
//
// Ordinary JSR instructions create subroutine frames, while RTS removes
// the matching subroutine frame. Hardware IRQ, NMI, and software BRK
// create interrupt frames, while RTI removes the matching interrupt frame.
//
// Stack-pointer transitions are validated before recording or removing
// execution frames.
//
// Parameters:
//   entry     - CPU state at the beginning of the traced execution boundary.
//   nextEntry - CPU state at the following chronological boundary.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::RecordTrackedCallTransition (const nes::cpu::trace_entry_t &entry,
	const nes::cpu::trace_entry_t &nextEntry)
{
	/*
	 * RESET abandons the previous execution context without returning
	 * through its active subroutine or interrupt frames.
	 *
	 * Discard the tracked active frames and recent-interrupt state,
	 * but preserve historical stack activity and high-water statistics.
	 */
	if (entry.interrupt == nes::cpu::CPU_TRACE_INTERRUPT_RESET) {
		ClearTrackedCallStack();
		fRecentInterrupt = recent_interrupt_info_t();

		return;
	}

	auto makeRoomForFrame = [&]() {
		if (fTrackedCallStackCount < kTrackedCallStackCapacity) {
			return;
		}

		for (int32 i = 1; i < kTrackedCallStackCapacity; i++) {
			fTrackedCallStack[i - 1] = fTrackedCallStack[i];
		}

		fTrackedCallStackCount = kTrackedCallStackCapacity - 1;
	};

	auto clearFramesFrom = [&](int32 firstIndex) {
		if (firstIndex < 0) {
			firstIndex = 0;
		}

		for (int32 i = firstIndex; i < fTrackedCallStackCount; i++) {
			fTrackedCallStack[i] = tracked_call_frame_t();
		}

		fTrackedCallStackCount = firstIndex;
	};

	auto recordRecentInterrupt = [&](tracked_call_frame_type type,
		uint16 sourceAddress, uint16 targetAddress) {
		fRecentInterrupt.valid = true;
		fRecentInterrupt.type = type;
		fRecentInterrupt.sourceAddress = sourceAddress;
		fRecentInterrupt.targetAddress = targetAddress;
		fRecentInterrupt.age = kRecentInterruptHoldFrames;
	};

	/*
	 * Hardware IRQ/NMI entry must be recognized before interpreting
	 * entry.bytes[0] as a normal opcode.
	 */
	if (entry.interrupt != nes::cpu::CPU_TRACE_INTERRUPT_NONE) {
		const uint8 expectedSP = static_cast<uint8>(entry.s - 3);

		if (nextEntry.s != expectedSP) {
			return;
		}

		tracked_call_frame_type interruptType;

		switch (entry.interrupt) {
			case nes::cpu::CPU_TRACE_INTERRUPT_IRQ:
				interruptType = TRACKED_CALL_FRAME_IRQ;
				break;

			case nes::cpu::CPU_TRACE_INTERRUPT_NMI:
				interruptType = TRACKED_CALL_FRAME_NMI;
				break;

			default:
				return;
		}

		makeRoomForFrame();

		tracked_call_frame_t &frame = fTrackedCallStack[fTrackedCallStackCount];

		frame = tracked_call_frame_t();
		frame.type = interruptType;
		frame.callSiteAddress = entry.pc;
		frame.targetAddress = nextEntry.pc;
		frame.resumeAddress = 0;
		frame.stackPointerBeforeCall = entry.s;
		frame.stackPointerAfterCall = nextEntry.s;
		frame.sequence = ++fTrackedCallSequence;

		fTrackedCallStackCount++;

		recordRecentInterrupt(interruptType, entry.pc, nextEntry.pc);

		return;
	}

	/*
	 * BRK
	 */
	if (entry.bytes[0] == 0x00) {
		const uint8 expectedSP = static_cast<uint8>(entry.s - 3);

		if (nextEntry.s != expectedSP) {
			return;
		}

		makeRoomForFrame();

		tracked_call_frame_t &frame = fTrackedCallStack[fTrackedCallStackCount];

		frame = tracked_call_frame_t();
		frame.type = TRACKED_CALL_FRAME_BRK;
		frame.callSiteAddress = entry.pc;
		frame.targetAddress = nextEntry.pc;
		frame.resumeAddress = static_cast<uint16>(entry.pc + 2);
		frame.stackPointerBeforeCall = entry.s;
		frame.stackPointerAfterCall = nextEntry.s;
		frame.sequence = ++fTrackedCallSequence;

		fTrackedCallStackCount++;

		recordRecentInterrupt(TRACKED_CALL_FRAME_BRK, entry.pc, nextEntry.pc);

		return;
	}

	/*
	 * JSR
	 */
	if (entry.bytes[0] == 0x20) {
		const uint8 expectedSP = static_cast<uint8>(entry.s - 2);

		if (nextEntry.s != expectedSP) {
			return;
		}

		makeRoomForFrame();

		tracked_call_frame_t &frame = fTrackedCallStack[fTrackedCallStackCount];

		frame = tracked_call_frame_t();
		frame.type = TRACKED_CALL_FRAME_JSR;
		frame.callSiteAddress = entry.pc;
		frame.targetAddress = static_cast<uint16>(entry.bytes[1] |
			(static_cast<uint16>(entry.bytes[2]) << 8));
		frame.resumeAddress = static_cast<uint16>(entry.pc + 3);
		frame.stackPointerBeforeCall = entry.s;
		frame.stackPointerAfterCall = nextEntry.s;
		frame.sequence = ++fTrackedCallSequence;

		fTrackedCallStackCount++;

		return;
	}

	/*
	 * RTS
	 */
	if (entry.bytes[0] == 0x60) {
		const uint8 expectedSP = static_cast<uint8>(entry.s + 2);

		if (nextEntry.s != expectedSP) {
			return;
		}

		if (fTrackedCallStackCount <= 0) {
			return;
		}

		int32 matchingIndex = -1;

		for (int32 i = fTrackedCallStackCount - 1; i >= 0; i--) {
			const tracked_call_frame_t &frame = fTrackedCallStack[i];

			if (frame.type != TRACKED_CALL_FRAME_JSR) {
				continue;
			}

			if (frame.resumeAddress == nextEntry.pc) {
				matchingIndex = i;

				break;
			}
		}

		if (matchingIndex < 0) {
			return;
		}

		clearFramesFrom(matchingIndex);

		return;
	}

	/*
	 * RTI
	 */
	if (entry.bytes[0] == 0x40) {
		const uint8 expectedSP = static_cast<uint8>(entry.s + 3);

		if (nextEntry.s != expectedSP) {
			return;
		}

		if (fTrackedCallStackCount <= 0) {
			return;
		}

		int32 interruptIndex = -1;

		for (int32 i = fTrackedCallStackCount - 1; i >= 0; i--) {
			const tracked_call_frame_type type = fTrackedCallStack[i].type;

			if (type == TRACKED_CALL_FRAME_IRQ
				|| type == TRACKED_CALL_FRAME_NMI
				|| type == TRACKED_CALL_FRAME_BRK) {
				interruptIndex = i;

				break;
			}
		}

		if (interruptIndex < 0) {
			return;
		}

		const tracked_call_frame_t &frame = fTrackedCallStack[interruptIndex];

		if (nextEntry.s != frame.stackPointerBeforeCall) {
			return;
		}

		clearFramesFrom(interruptIndex);

		return;
	}
}


// -----------------------------------------------------------------------------
// StackView::StackWarningText
//
// Returns a warning string for suspicious conditions represented by the current
// StackView snapshot.
//
// The warning state uses the displayed stack pointer rather than independently
// sampling the live CPU, so warnings remain consistent with frozen stack data.
//
// Parameters:
//   None.
//
// Returns:
//   Warning text, or nullptr when no warning is active.
// -----------------------------------------------------------------------------
const char*
StackView::StackWarningText() const
{
	const uint8 sp = DisplayStackPointer();

	if (fStackWrapWarningAge > 0) {
		return "SP wrapped";
	}

	if (sp <= 0x07) {
		return "critical";
	}

	if (sp <= 0x1f) {
		return "nearly full";
	}

	return nullptr;
}


// -----------------------------------------------------------------------------
// StackView::HasROMLoaded
//
// Returns whether a cartridge mapper is currently available.
//
// Parameters:
//   None.
//
// Returns:
//   true if a ROM is loaded
// -----------------------------------------------------------------------------
bool
StackView::HasROMLoaded() const
{
	return nes::cart.mapper() != nullptr;
}


// -----------------------------------------------------------------------------
// StackView::AddressForPoint
//
// Converts a mouse position over the stack grid into the corresponding
// absolute stack-page address.
//
// Parameters:
//   where   - Mouse position in view coordinates.
//   address - Receives the matching address in the range $0100-$01FF.
//
// Returns:
//   true if the point is inside a stack byte cell; false otherwise.
// -----------------------------------------------------------------------------
bool
StackView::AddressForPoint (BPoint where, uint16& address) const
{
	BRect panel(4.0f, 174.0f, Bounds().right - 4.0f, 448.0f);

	if (!panel.Contains(where)) {
		return false;
	}

	const float firstCellX = panel.left + 52.0f;
	const float firstCellY = panel.top + 54.0f;

	const float cellW = 27.0f;
	const float cellH = 14.0f;

	const float gridLeft = firstCellX - 2.0f;
	const float gridTop = firstCellY - 11.0f;
	const float gridRight = gridLeft + 16.0f * cellW;
	const float gridBottom = gridTop + 16.0f * cellH;

	if (where.x < gridLeft || where.x >= gridRight || where.y < gridTop || where.y >= gridBottom) {
		return false;
	}

	const int32 col = static_cast<int32>((where.x - gridLeft) / cellW);
	const int32 row = static_cast<int32>((where.y - gridTop) / cellH);

	if (col < 0 || col >= 16 || row < 0 || row >= 16) {
		return false;
	}

	const uint16 rowBase = static_cast<uint16>(0x1f0 - row * 16);
	address = static_cast<uint16>(rowBase + col);
	
	return true;
}


// -----------------------------------------------------------------------------
// StackView::MoveSelection
//
// Moves the selected stack address by a signed delta.
//
// Parameters:
//   delta - Signed movement amount.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::MoveSelection (int32 delta)
{
	int32 address = fHasSelectedAddress ? static_cast<int32>(fSelectedAddress) 
										: static_cast<int32>(DisplayStackPointerAddress());

	address += delta;

	if (address < 0x100) {
		address = 0x100;
	}

	if (address > 0x1ff) {
		address = 0x1ff;
	}

	fHasSelectedAddress = true;
	fSelectedAddress = static_cast<uint16>(address);

	Invalidate();
}


// -----------------------------------------------------------------------------
// StackView::StackPointer
//
// Returns the current CPU stack pointer register.
//
// Parameters:
//   None.
//
// Returns:
//   CPU S register.
// -----------------------------------------------------------------------------
uint8
StackView::StackPointer() const
{
	return nes::cpu::debug_s();
}


// -----------------------------------------------------------------------------
// StackView::StackPointerAddress
//
// Returns the current absolute stack address represented by the CPU stack
// pointer register.
//
// Parameters:
//   None.
//
// Returns:
//   Stack address $0100 + S.
// -----------------------------------------------------------------------------
uint16
StackView::StackPointerAddress() const
{
	return static_cast<uint16>(0x100 + StackPointer());
}


// -----------------------------------------------------------------------------
// StackView::DisplayStackPointer
//
// Returns the stack pointer represented by the current StackView snapshot.
//
// Once a valid stack snapshot exists, the captured S value is returned so the
// stack bytes, SP marker, used/free calculations, and inspectors all describe
// the same moment in CPU execution.
//
// Before the first snapshot is available, the live CPU S register is used as a
// fallback.
//
// Parameters:
//   None.
//
// Returns:
//   Stack pointer represented by the current debugger display.
// -----------------------------------------------------------------------------
uint8
StackView::DisplayStackPointer() const
{
	if (fHaveSnapshot) {
		return fSnapshotStackPointer;
	}

	return StackPointer();
}


// -----------------------------------------------------------------------------
// StackView::DisplayStackPointerAddress
//
// Returns the absolute stack-page address represented by the StackView
// snapshot's stack pointer.
//
// Parameters:
//   None.
//
// Returns:
//   Stack address $0100 + displayed S.
// -----------------------------------------------------------------------------
uint16
StackView::DisplayStackPointerAddress() const
{
	return static_cast<uint16>(0x100 + DisplayStackPointer());
}


// -----------------------------------------------------------------------------
// StackView::UpdateStackHighWater
//
// Tracks maximum observed stack depth relative to the highest normal stack
// pointer observed while the debugger is running.
//
// Because the 6502 stack grows downward, smaller S values represent deeper
// stack usage.
//
// If a higher S value is later observed, it becomes the new baseline. This is
// important during startup/reset, where the debugger may briefly observe an
// uninitialized or transitional S value such as $00.
//
// Peak depth is stored independently, so discovering a new higher baseline
// does not erase a legitimate previously observed peak.
//
// Parameters:
//   sp - Current CPU stack pointer.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::UpdateStackHighWater(uint8 sp)
{
	if (!fHaveStackHighWater) {
		fStackBaselinePointer = sp;
		fLowestStackPointer = sp;
		fPeakStackDepth = 0;
		fHaveStackHighWater = true;
		return;
	}

	/*
	 * A higher SP represents a shallower stack and therefore a better
	 * candidate for the normal/base stack level.
	 *
	 * Start a new depth-measurement range from this baseline, but preserve
	 * any peak depth already recorded.
	 */
	if (sp > fStackBaselinePointer) {
		fStackBaselinePointer = sp;
		fLowestStackPointer = sp;
		return;
	}

	if (sp < fLowestStackPointer) {
		fLowestStackPointer = sp;
	}

	const uint16 depth = static_cast<uint16>(fStackBaselinePointer - sp);

	if (depth > fPeakStackDepth) {
		fPeakStackDepth = depth;
	}
}


// -----------------------------------------------------------------------------
// StackView::RequestTraceSnapshot
//
// Requests a coherent chronological CPU trace snapshot from the main
// emulator window.
//
// Requests are asynchronous so StackView does not wait for the main
// window while holding its own looper lock. Only one request is normally
// outstanding at a time.
//
// Delayed replies from abandoned requests are rejected using the request
// identifier.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::RequestTraceSnapshot()
{
	static const bigtime_t kRequestTimeout = 3000000;

	if (!fParent || !Window()) {
		return;
	}

	const bigtime_t now = system_time();

	if (fTraceRequestPending) {
		if (now - fTraceRequestTime < kRequestTimeout) {
			return;
		}

		fTraceRequestPending = false;
	}

	BMessenger target(fParent);
	BMessenger replyTo(this);

	if (!target.IsValid() || !replyTo.IsValid()) {
		return;
	}

	++fTraceRequestID;

	BMessage request(PretendoWindow::messages::DEBUG_REQUEST_CPU_TRACE);

	if (request.AddMessenger("reply_to", replyTo) != B_OK) {
		return;
	}

	if (request.AddInt64("request_id", fTraceRequestID) != B_OK) {
		return;
	}

	if (target.SendMessage(&request,
		static_cast<BHandler *>(nullptr), 0) != B_OK) {
		return;
	}

	fTraceRequestPending = true;
	fTraceRequestTime = now;
}


// -----------------------------------------------------------------------------
// StackView::HandleTraceSnapshot
//
// Receives a synchronized chronological CPU trace snapshot acquired by
// the main emulator window.
//
// Obsolete requests, failed acquisitions, invalid entry counts, and
// malformed binary payloads are rejected before processing any stack
// transitions.
//
// Trace entries are copied into properly aligned local storage before
// being interpreted.
//
// Empty snapshots are passed to the trace processor so previously
// retained tracking state can be invalidated when necessary.
//
// A backwards trace cycle count indicates an observed execution-epoch
// restart and resets run-specific StackView state.
//
// Parameters:
//   message - Incoming CPU trace snapshot reply.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::HandleTraceSnapshot (BMessage *message)
{
	static_assert(
		std::is_trivially_copyable<nes::cpu::trace_entry_t>::value,
		"CPU trace entries must support binary copying");

	if (!message) {
		return;
	}

	int64 requestID = 0;

	if (message->FindInt64("request_id", &requestID) != B_OK) {
		return;
	}

	if (!fTraceRequestPending || requestID != fTraceRequestID) {
		return;
	}

	fTraceRequestPending = false;
	fTraceRequestTime = 0;

	bool success = false;

	if (message->FindBool("success", &success) != B_OK || !success) {
		return;
	}

	int32 count = 0;

	if (message->FindInt32("count", &count) != B_OK) {
		return;
	}

	if (count < 0 || count > static_cast<int32>(nes::cpu::CPU_TRACE_CAPACITY)) {
		return;
	}

	if (count == 0) {
		CaptureInstructionStackHistory(nullptr, 0);
		Invalidate();

		return;
	}

	const void *data = nullptr;
	ssize_t dataSize = 0;

	if (message->FindData("entries", B_RAW_TYPE, &data, &dataSize) != B_OK) {
		return;
	}

	const ssize_t expectedSize = static_cast<ssize_t>(count * sizeof(nes::cpu::trace_entry_t));

	if (!data || dataSize != expectedSize) {
		return;
	}

	std::vector<nes::cpu::trace_entry_t> entries(
		static_cast<size_t>(count));

	std::memcpy(entries.data(), data,
		static_cast<size_t>(expectedSize));

	/*
	 * Detect an observed execution-epoch restart using the
	 * synchronized trace snapshot.
	 */
	if (fHaveTraceCursor) {
		const nes::cpu::trace_entry_t &newestEntry = entries.back();

		if (newestEntry.cycle < fNextTraceCycle) {
			ResetDebuggerState();
		}
	}

	CaptureInstructionStackHistory(entries.data(), static_cast<uint32>(entries.size()));

	Invalidate();
}


// -----------------------------------------------------------------------------
// StackView::ResetTraceSnapshotState
//
// Invalidates outstanding asynchronous CPU trace snapshot requests.
//
// Advancing the request identifier prevents obsolete replies from
// restoring execution history after the debugger state has been reset.
//
// Parameters:
//   None.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::ResetTraceSnapshotState()
{
	++fTraceRequestID;

	fTraceRequestPending = false;
	fTraceRequestTime = 0;
}


// -----------------------------------------------------------------------------
// StackView::CaptureInstructionStackHistory
//
// Processes newly retained CPU trace entries from a synchronized
// chronological snapshot.
//
// Each adjacent pair represents the CPU state before an instruction or
// interrupt sequence and the state at the following instruction boundary.
//
// The newest entry is retained as the cursor for the next observation,
// because its completed transition cannot yet be established.
//
// If the cursor is still present in the next chronological snapshot,
// processing continues from that entry without replaying previously
// processed transitions.
//
// If the cursor is missing, unprocessed trace history may have been
// lost. Previously tracked execution frames are no longer reliable and
// are discarded before processing the available chronological history.
//
// A full initial snapshot may also lack earlier execution history.
// In either case, the tracked execution stack is marked incomplete.
//
// Parameters:
//   entries - Chronological CPU trace snapshot.
//   count   - Number of retained trace entries.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::CaptureInstructionStackHistory (const nes::cpu::trace_entry_t *entries, uint32 count)
{
	/*
	 * An empty trace cannot establish continuity with an earlier
	 * observation.
	 */
	if (count == 0) {
		if (fHaveTraceCursor) {
			ClearTrackedCallStack();
			fRecentInterrupt = recent_interrupt_info_t();
			fTraceTrackingIncomplete = true;
		}

		fHaveTraceCursor = false;
		fNextTraceCycle = 0;

		return;
	}

	if (!entries) {
		return;
	}

	uint32 firstIndex = 0;

	/*
	 * Locate the previously retained successor entry.
	 */
	if (fHaveTraceCursor) {
		bool foundCursor = false;

		for (uint32 i = 0; i < count; i++) {
			if (entries[i].cycle == fNextTraceCycle) {
				firstIndex = i;
				foundCursor = true;

				break;
			}
		}

		/*
		 * The previous successor is no longer retained.
		 *
		 * Missing transitions may include returns from previously
		 * tracked subroutines or interrupts. Discard unreliable
		 * active frames and reconstruct from retained history.
		 */
		if (!foundCursor) {
			ClearTrackedCallStack();
			fRecentInterrupt = recent_interrupt_info_t();
			fTraceTrackingIncomplete = true;
			firstIndex = 0;
		}
	} else if (count == nes::cpu::CPU_TRACE_CAPACITY) {
		/*
		 * Tracking begins with a full trace buffer, so earlier
		 * execution history may already have been overwritten.
		 */
		fTraceTrackingIncomplete = true;
	}

	/*
	 * Process only transitions that have not previously been
	 * established.
	 */
	for (uint32 i = firstIndex; i + 1 < count; i++) {
		const nes::cpu::trace_entry_t &entry = entries[i];
		const nes::cpu::trace_entry_t &nextEntry = entries[i + 1];

		RecordInstructionStackActivity(entry, nextEntry);
		RecordInterruptStackActivity(entry, nextEntry);
		RecordTrackedCallTransition(entry, nextEntry);
	}

	/*
	 * Preserve the newest entry as the next unprocessed transition.
	 *
	 * Its successor will become available when another instruction
	 * or interrupt boundary is recorded.
	 */
	fNextTraceCycle = entries[count - 1].cycle;
	fHaveTraceCursor = true;
}


// -----------------------------------------------------------------------------
// StackView::RecordInterruptStackActivity
//
// Records hardware IRQ/NMI and software BRK interrupt-entry stack activity
// using two consecutive chronological CPU trace entries.
//
// Hardware execution metadata takes priority over captured opcode bytes.
// A captured BRK opcode is interpreted as a software interrupt only when
// no hardware execution sequence was selected.
//
// RESET adjusts the stack pointer without creating an ordinary interrupt
// stack frame and is therefore excluded from interrupt-entry history.
//
// Ordinary interrupt entry must produce the expected three-byte stack
// pointer decrement before an activity record is retained.
//
// Parameters:
//   entry     - CPU state at the beginning of the traced execution boundary.
//   nextEntry - CPU state at the following chronological boundary.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::RecordInterruptStackActivity (const nes::cpu::trace_entry_t &entry,
	const nes::cpu::trace_entry_t &nextEntry)
{
	stack_activity_t activity;

	/*
	 * Classify the actual execution sequence before interpreting
	 * the captured opcode byte.
	 */
	switch (entry.interrupt) {
		case nes::cpu::CPU_TRACE_INTERRUPT_RESET:
			return;

		case nes::cpu::CPU_TRACE_INTERRUPT_NMI:
			activity.type = STACK_ACTIVITY_NMI;
			break;

		case nes::cpu::CPU_TRACE_INTERRUPT_IRQ:
			activity.type = STACK_ACTIVITY_IRQ;
			break;

		case nes::cpu::CPU_TRACE_INTERRUPT_NONE:
			if (entry.bytes[0] != 0x00) {
				return;
			}

			activity.type = STACK_ACTIVITY_BRK;
			break;

		default:
			return;
	}

	/*
	 * All ordinary interrupt-entry frames consume three stack bytes.
	 */
	const uint8 expectedInterruptSP = static_cast<uint8>(entry.s - 3);

	if (nextEntry.s != expectedInterruptSP) {
		return;
	}

	activity.oldSP = entry.s;
	activity.newSP = nextEntry.s;
	activity.instructionAddress = entry.pc;
	activity.opcode = entry.bytes[0];
	activity.resumeAddress = nextEntry.pc;
	activity.count = 3;

	/*
	 * Interrupt entry writes to:
	 *
	 *   $0100 + S
	 *   $0100 + S - 1
	 *   $0100 + S - 2
	 *
	 * Preserve normal 8-bit stack-pointer wrapping when calculating
	 * the endpoints of the affected stack-page range.
	 */
	activity.firstAddress = static_cast<uint16>(0x100 +
		static_cast<uint8>(entry.s - 2));

	activity.lastAddress = static_cast<uint16>(0x100 + entry.s);

	activity.sequence = ++fStackActivitySequence;

	fStackHistory[fStackHistoryNext] = activity;
	fStackHistoryNext = (fStackHistoryNext + 1) % kStackHistoryCapacity;

	if (fStackHistoryCount < kStackHistoryCapacity) {
		fStackHistoryCount++;
	}
}


// -----------------------------------------------------------------------------
// StackView::RecordInstructionStackActivity
//
// Records a stack-affecting CPU instruction using two consecutive
// chronological CPU trace entries.
//
// Hardware RESET, NMI, and IRQ execution sequences are excluded before
// interpreting captured opcode bytes as ordinary instructions.
//
// entry contains CPU state immediately before the ordinary instruction.
// nextEntry contains CPU state at the following chronological boundary,
// including the resulting stack pointer and register values.
//
// The instruction's expected stack-pointer transition is validated before
// an activity record is retained. This prevents unrelated or unexplained
// stack-pointer movement from being attributed to the captured instruction.
//
// Parameters:
//   entry     - CPU state before the traced instruction.
//   nextEntry - CPU state at the following chronological boundary.
//
// Returns:
//   Nothing.
// -----------------------------------------------------------------------------
void
StackView::RecordInstructionStackActivity (const nes::cpu::trace_entry_t &entry,
	const nes::cpu::trace_entry_t &nextEntry)
{
	/*
	 * Hardware execution sequences do not execute the ordinary
	 * opcode retained in the trace entry.
	 *
	 * IRQ and NMI stack activity is handled separately by
	 * RecordInterruptStackActivity(). RESET does not create an
	 * ordinary instruction-driven stack activity record.
	 */
	if (entry.interrupt != nes::cpu::CPU_TRACE_INTERRUPT_NONE) {
		return;
	}

	stack_activity_t activity;

	activity.oldSP = entry.s;
	activity.newSP = nextEntry.s;

	activity.instructionAddress = entry.pc;
	activity.opcode = entry.bytes[0];

	activity.resumeAddress = nextEntry.pc;
	activity.resultA = nextEntry.a;
	activity.resultP = nextEntry.p;

	bool recognized = true;

	switch (entry.bytes[0]) {
		case 0x48:	// PHA
			activity.type = STACK_ACTIVITY_PHA;
			activity.count = 1;
			activity.firstAddress = static_cast<uint16>(0x100 + entry.s);
			activity.lastAddress = activity.firstAddress;
			activity.value = entry.a;
			break;

		case 0x08:	// PHP
			activity.type = STACK_ACTIVITY_PHP;
			activity.count = 1;
			activity.firstAddress = static_cast<uint16>(0x100 + entry.s);
			activity.lastAddress = activity.firstAddress;
			activity.value = entry.p;
			break;

		case 0x68:	// PLA
			activity.type = STACK_ACTIVITY_PLA;
			activity.count = 1;
			activity.firstAddress = static_cast<uint16>(0x100 +
				static_cast<uint8>(entry.s + 1));
			activity.lastAddress = activity.firstAddress;
			break;

		case 0x28:	// PLP
			activity.type = STACK_ACTIVITY_PLP;
			activity.count = 1;
			activity.firstAddress = static_cast<uint16>(0x100 +
				static_cast<uint8>(entry.s + 1));
			activity.lastAddress = activity.firstAddress;
			break;

		case 0x20:	// JSR
			activity.type = STACK_ACTIVITY_JSR;
			activity.count = 2;
			activity.firstAddress = static_cast<uint16>(0x100 +
				static_cast<uint8>(entry.s - 1));
			activity.lastAddress = static_cast<uint16>(0x100 + entry.s);
			activity.targetAddress = static_cast<uint16>(entry.bytes[1] |
				(static_cast<uint16>(entry.bytes[2]) << 8));
			break;

		case 0x60:	// RTS
			activity.type = STACK_ACTIVITY_RTS;
			activity.count = 2;
			activity.firstAddress = static_cast<uint16>(0x100 +
				static_cast<uint8>(entry.s + 1));
			activity.lastAddress = static_cast<uint16>(0x100 +
				static_cast<uint8>(entry.s + 2));
			break;

		case 0x40:	// RTI
			activity.type = STACK_ACTIVITY_RTI;
			activity.count = 3;
			activity.firstAddress = static_cast<uint16>(0x100 +
				static_cast<uint8>(entry.s + 1));
			activity.lastAddress = static_cast<uint16>(0x100 +
				static_cast<uint8>(entry.s + 3));
			break;

		default:
			recognized = false;
			break;
	}

	if (!recognized) {
		return;
	}

	/*
	 * Verify the SP transition before recording the event.
	 *
	 * uint8 arithmetic intentionally preserves normal 6502 stack wrapping.
	 */
	uint8 expectedSP = entry.s;

	switch (activity.type) {
		case STACK_ACTIVITY_PHA:
		case STACK_ACTIVITY_PHP:
			expectedSP = static_cast<uint8>(entry.s - 1);
			break;

		case STACK_ACTIVITY_PLA:
		case STACK_ACTIVITY_PLP:
			expectedSP = static_cast<uint8>(entry.s + 1);
			break;

		case STACK_ACTIVITY_JSR:
			expectedSP = static_cast<uint8>(entry.s - 2);
			break;

		case STACK_ACTIVITY_RTS:
			expectedSP = static_cast<uint8>(entry.s + 2);
			break;

		case STACK_ACTIVITY_RTI:
			expectedSP = static_cast<uint8>(entry.s + 3);
			break;

		default:
			break;
	}

	if (nextEntry.s != expectedSP) {
		/*
		 * Do not attribute unexplained SP movement between the
		 * two traced boundaries to the captured instruction.
		 */
		return;
	}

	activity.sequence = ++fStackActivitySequence;

	fStackHistory[fStackHistoryNext] = activity;
	fStackHistoryNext = (fStackHistoryNext + 1) % kStackHistoryCapacity;

	if (fStackHistoryCount < kStackHistoryCapacity) {
		fStackHistoryCount++;
	}
}

