#ifndef _CPU_TRACE_VIEW_H_
#define _CPU_TRACE_VIEW_H_

#include <Messenger.h>

#include <cmath>
#include <cstring>
#include <type_traits>
#include <vector>

#include "PretendoWindow.h"


class BScrollBar;
class CPUTraceScrollBar;
class PretendoWindow;


// -----------------------------------------------------------------------------
// CPUTraceFrozenEntry
//
// Stable row data captured when the CPU trace view is frozen.  The CPU trace
// entry stores cycle/register/opcode data, while instruction stores the decoded
// instruction text as it appeared at freeze time.
// -----------------------------------------------------------------------------
struct cpu_trace_frozen_entry_t {
	nes::cpu::trace_entry_t trace;
	BString instruction;
};


// -----------------------------------------------------------------------------
// CPUTraceView
//
// Displays the recent CPU execution trace captured by the CPU core.  The trace
// is a circular history of executed instructions, including cycle count,
// instruction address, opcode bytes, decoded instruction text, and CPU register
// state.
//
// Initial controls:
//
//   Space - freeze/unfreeze the trace view
//   C     - clear CPU trace history
//   End   - follow newest trace entry
// -----------------------------------------------------------------------------
class CPUTraceView : public BView
{
	public:
			CPUTraceView(BRect frame, PretendoWindow *parent);
	virtual ~CPUTraceView();

	public:
	virtual void AttachedToWindow();
	virtual void Draw (BRect updateRect);
	virtual void KeyDown (const char *bytes, int32 numBytes);
	virtual void MessageReceived (BMessage *message);
	virtual void MouseDown (BPoint where);
	virtual void Pulse();
	virtual void FrameResized (float width, float height);

	public:
	bool HandleShortcut (const char *bytes, int32 numBytes);
	bool SelectedTraceAddress (uint16 &address) const;
	void Clear();

	public:
	void ToggleFreeze();
	void ClearTrace();
	void FollowNewest();

	private:
	void DrawHeaderPanel();
	void DrawTracePanel();
	void DrawNoROMMessage (BRect panel);
	void DrawSelectedTraceInfo (BRect panel);
	bool SelectedTraceEntry (nes::cpu::trace_entry_t &entry, BString &instruction) const;

	private:
	bool HasROMLoaded() const;

	private:
	void ScrollLines (int32 lines);
	void JumpToNewest();

	private:
	uint32 TraceDisplayCount() const;
	bool TraceDisplayEntry (uint32 index, nes::cpu::trace_entry_t &entry) const;
	bool TraceDisplayInstruction (uint32 index, BString &instruction, uint8 &length) const;
	bool TraceIndexForPoint (BPoint where, uint32 &index) const;
	void CaptureSnapshot();

	private:
	void RequestTraceSnapshot();
	void HandleTraceSnapshot (BMessage *message);
	void ResetTraceSnapshotState();

	private:
	void LayoutScrollBar();
	void UpdateScrollBar();
	void ScrollBarChanged (float value);
	int32 VisibleTraceRows() const;

	private:
	friend class CPUTraceScrollBar;
	BScrollBar *fScrollBar = nullptr;
	bool fUpdatingScrollBar = false;

	private:
	bool fFreezeUpdates = false;
	bool fFollowNewest = true;

	private:
	uint32 fBaseTraceIndex = 0;
	std::vector<cpu_trace_frozen_entry_t> fFrozenEntries;
	bool fHasSelectedTraceIndex = false;
	uint32 fSelectedTraceIndex = 0;
	
	private:
	std::vector<nes::cpu::trace_entry_t> fLiveEntries;

	int64 fTraceRequestID = 0;
	bool fTraceRequestPending = false;
	bigtime_t fTraceRequestTime = 0;
	bool fHaveLiveSnapshot = false;

	private:
	PretendoWindow *fParent = nullptr;
	
};

#endif // _CPU_TRACE_VIEW_H_
