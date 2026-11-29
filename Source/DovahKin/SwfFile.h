// Flash movies (.swf) as the game's menus use them (Interface\*.swf, Scaleform): read from scratch with Adobe's "SWF File
// Format Specification" (version 10) as the manual. Kept: shapes (styles + edges), bitmaps, sprites (timelines: what each frame
// places, moves, removes), edit texts, exports, frame labels and the ActionScript bytes (not run here). Each tag says how long
// it is, so a reader that ends a tag early or late is caught: DumpRefs -Swf checks every .swf in the archives.
#pragma once
#include "CoreMinimal.h"

struct FSwf
{
	struct FMat { float A = 1, B = 0, C = 0, D = 1, Tx = 0, Ty = 0; FVector2f Apply(const FVector2f& P) const { return {A * P.X + C * P.Y + Tx, B * P.X + D * P.Y + Ty}; } };   // twips
	struct FCx { float Mul[4] = {1, 1, 1, 1}, Add[4] = {0, 0, 0, 0}; };   // r, g, b, a: colour * Mul + Add (0..255)
	struct FFill { uint8 Type = 0; FColor Color = FColor::Black; FMat M; TArray<TPair<uint8, FColor>> Grad; uint16 Bitmap = 0; };   // 0 solid, 0x10 linear, 0x12 radial, 0x13 focal, 0x40..0x43 bitmap
	struct FLine { uint16 Width = 0; FColor Color = FColor::Black; };
	struct FEdge { FVector2f From, Ctrl, To; bool bCurve = false; int32 Fill0 = 0, Fill1 = 0, Line = 0; };   // styles: index + 1 into Fills / Lines (0 = none)
	struct FShape { FBox2f Bounds; TArray<FFill> Fills; TArray<FLine> Lines; TArray<FEdge> Edges; };
	struct FBitmap { int32 W = 0, H = 0; TArray<FColor> Pixels; };   // straight alpha
	struct FPlace                                                    // one display-list change (PlaceObject2/3, RemoveObject/2)
	{
		bool bRemove = false, bMove = false, bChar = false, bMatrix = false, bCx = false, bRatio = false, bName = false, bClip = false;
		uint16 Depth = 0, Char = 0, Ratio = 0, ClipDepth = 0; uint8 Blend = 0; FMat M; FCx Cx; FString Name;
		TArray<uint8> Init;                              // onClipEvent(initialize / construct) code (AS2): run on the new thing before its class
	};
	struct FText { FBox2f Bounds; uint16 Font = 0, Height = 0; FColor Color = FColor::White; uint8 Align = 0; bool bHtml = false; FString Var, Initial; };
	struct FFont                                                     // DefineFont2 / DefineFont3: glyph shapes (one solid fill), their character codes, layout
	{
		FString Name; uint8 Flags = 0; float Em = 1024, Ascent = 0, Descent = 0, Leading = 0;   // Em: 1024 units (DefineFont3: x20)
		TArray<FShape> Glyphs; TArray<float> Advance; TMap<uint16, int32> ByCode;
	};
	struct FSprite
	{
		uint16 FrameCount = 0;
		TArray<TArray<FPlace>> Frames;                   // per frame, in tag order
		TMap<FString, int32> Labels;                     // frame label -> frame
		TArray<TPair<int32, TArray<uint8>>> Actions;     // DoAction bytes (AS2) with their frame
	};

	uint8 Version = 0; FBox2f Stage; float FrameRate = 0; FColor Background = FColor::Black;
	TMap<uint16, FShape> Shapes; TMap<uint16, FBitmap> Bitmaps; TMap<uint16, FSprite> Sprites; TMap<uint16, FText> Texts;
	TSet<uint16> Others;                                 // defined but not kept (DefineFont 1, buttons, morph shapes)
	TMap<uint16, FFont> Fonts;
	TMap<FString, TSharedPtr<const FFont>> NamedFonts;   // imported font names ($EverywhereFont ...) -> the font, from LinkFonts
	// Scaleform fonts: the movie imports names (gfxfontlib.swf); FontConfig (Interface\fontconfig.txt) maps each to a font in its
	// fontlib movies (fonts_en.swf ...). Read: a file from the game's archives. Log: what was linked or not.
	void LinkFonts(const FString& FontConfig, TFunctionRef<bool(const FString&, TArray<uint8>&)> Read, TArray<FString>& Log);
	// Imported sprites (inventorymenu.swf's lists): each placed import merged in from its source movie (OpenSky swf-display-list.md). MoviePath: this movie's archive path (interface\inventorymenu.swf). Call before LinkFonts.
	void LinkImports(const FString& MoviePath, TFunctionRef<bool(const FString&, TArray<uint8>&)> Read, TArray<FString>& Log);
	FSprite Root;
	TMap<FString, uint16> Exports; TMap<uint16, FString> Imports, ImportFrom;   // name <-> character id; ImportFrom: the movie it comes from (ImportAssets2 url)
	TArray<TPair<uint16, TArray<uint8>>> InitActions;    // DoInitAction (sprite id, AS2 bytes)
	TMap<FString, int32> TagCount;                       // check: tags by name
	TArray<FString> Problems;                            // check: tags read short or long, places of characters not defined

	bool Load(const TArray<uint8>& Bytes, FString& Error);
	bool Defined(uint16 Id) const { return Shapes.Contains(Id) || Bitmaps.Contains(Id) || Sprites.Contains(Id) || Texts.Contains(Id) || Fonts.Contains(Id) || Others.Contains(Id) || Imports.Contains(Id); }

	// Playing: a placed thing and, for a sprite, what its own timeline shows at its frame.
	struct FInst
	{
		int32 Depth = 0; uint16 Char = 0, ClipDepth = 0; FMat M; FCx Cx; FString Name, Text; int32 Frame = -1; TArray<uint8> Init;   // Depth: timeline depth - 16384 (as scripts see it), script-made >= 0; Init: its place's clip-event code
		bool bVisible = true, bPlaying = true, bMoved = false, bScriptMade = false;   // bMoved: a script set its place / look, the timeline no longer does
		FInst* Parent = nullptr;
		TArray<TSharedPtr<FInst>> Kids;                  // lowest depth first
		TSharedPtr<struct FAsObj> Obj;                   // its script object (made when a script first touches it)
	};
	static FMat Mul(const FMat& P, const FMat& C);       // C, then P
	// A sprite's display list at Frame (its timeline replayed from frame 0; kids keep their own frame, new sprites start at 0).
	// Born: the new instances (all levels); Entered: (instance, frame) whose frame scripts should run.
	void GoTo(FInst& I, int32 Frame, TArray<FInst*>* Born = nullptr, TArray<TPair<FInst*, int32>>* Entered = nullptr) const;
	FInst* Find(FInst& I, const FString& Path) const;    // by instance names, "a/b/c"
	int32 Label(const FInst& I, const FString& Name) const;   // a frame label of this sprite, -1 none
	int32 Frames(const FInst& I) const;                  // how many frames its timeline has (1 for shapes)
	// Draw into Out (W x H, colour times alpha), ToPx: stage twips -> pixels. Not drawn yet (marked): blend modes, filters.
	// Rows (optional): in = the rows of Out that hold pixels (only those are cleared when Out is already W x H), out = the rows drawn now.
	void Render(const FInst& Root, const FMat& ToPx, int32 W, int32 H, TArray<FLinearColor>& Out, TBitArray<>* Rows = nullptr) const;
private:
	mutable TBitArray<>* Rows = nullptr; mutable const TArray<FLinearColor>* RowsOf = nullptr;   // set during a Render with Rows: the buffer whose drawn rows are marked
	void Mark(const TArray<FLinearColor>& Out, int32 Y0, int32 Y1) const { if (Rows && &Out == RowsOf && Y1 > Y0) Rows->SetRange(Y0, Y1 - Y0, true); }
	void Draw(const FInst& I, const FMat& M, const FCx& Cx, int32 W, int32 H, TArray<FLinearColor>& Out) const;
	void DrawShape(const FShape& S, const FMat& M, const FCx& Cx, int32 W, int32 H, TArray<FLinearColor>& Out) const;
	void DrawText(const FInst& I, const FText& T, const FMat& M, const FCx& Cx, int32 W, int32 H, TArray<FLinearColor>& Out) const;
	void Box(const FInst& I, const FMat& M, FBox2f& Out) const;   // where it lands (pixels), shapes and texts
};

// A movie playing with its own ActionScript 2 code run (written from the same spec, chapter "Actions", SWF 5-7 actions):
// init code, frame scripts, classes (Object.registerClass), timelines at the movie's frame rate, onEnterFrame.
// What the code asks for that is not built yet is counted in NotRun (DumpRefs -Swf -Show lists it).
class FSwfPlayer
{
public:
	bool Start(const TSharedPtr<FSwf>& Movie);           // init code, then frame 0 of the main timeline
	void Tick(float Dt);
	struct FArg { bool bStr = false, bUndef = false; double N = 0; FString S; FArg() : bUndef(true) {} FArg(double V) : N(V) {} FArg(const TCHAR* V) : bStr(true), S(V) {} FArg(const FString& V) : bStr(true), S(V) {} TArray<FString> L; FArg(const TArray<FString>& V) : L(V) {} };   // a number, a string or (FArg()) undefined
	bool Call(const FString& Path, const TArray<FArg>& Args, const TArray<TPair<FString, FArg>>& Obj = {});   // a script function by dotted path from _root (or "_global." first), its arguments in order, then (when Obj has fields) one plain object
	bool PressListEntry(const FString& List, const FString& Handler, int32 Index); // native event with the original entry object: custom menu presentation keeps the movie's action indices
	bool SetNumbers(const FString& Path, const TArray<double>& Values);   // a new Array of these numbers at a dotted path from _root (HUDMovieBaseInstance.CompassTargetDataA); false = path not found
	bool SetRows(const FString& Path, const TArray<TArray<TPair<FString, FArg>>>& Rows);   // a new Array of plain objects (one per row: field, value) at a dotted path from _root (a list's EntriesA); false = path not found
	bool SetValue(const FString& Path, const FArg& Value);   // one value at a dotted path from _root (iSelectedIndex, bHasMiscQuests); false = path not found
	bool SetList(const FString& Path, const TArray<FArg>& Values);   // a flat Array of values at a dotted path (from _root, or "_global." for a class's statics: StatsMenu.SkillStatsA)
	bool Focus(const FString& Path);                     // Selection.setFocus on that clip (dotted path from _root), so the movie's focus listeners (CLIK FocusHandler) hear it
	bool Answer(const FString& Id, const FArg& Value);   // a game handler's value back to the movie: Id = the GameCalls argument GameDelegate put first; only a live responseHash key gets it (GameDelegate.receiveResponse; OpenSky as2-game-delegate.md)
	TFunction<void(const FString& Name, const TArray<FString>& Args, TArray<TArray<TPair<FString, FArg>>>& Rows)> OnListAsk;   // a game call that hands over an Array (an options or key list): its rows (text and number fields) to change and add to, answered inside the call because the movie reads the list right after
	bool Refill(const TArray<TArray<TPair<FString, FArg>>>& Rows);   // the Array of the last OnListAsk filled again with these rows (a key remap ends later than its ask)
	bool bRouteKeys = false;                             // key presses also go to the menu's handleInput / CLIK FocusHandler when the movie has no InputDelegate (OpenSky as2-input.md); off = Key listeners only (start / race / wait menus as before)
	void Key(int32 Code, bool bDown);                   // a key to the movie's Key listeners (onKeyDown / onKeyUp, Key.getCode = Code: Flash key codes = Windows virtual keys)
	void Mouse(float X, float Y, int32 W, int32 H, bool bDown);   // the pointer at X, Y in a Render of W x H, button held or not: Mouse listeners, and onRollOver / onRollOut / onPress / onRelease / onReleaseOutside on the clip under it
	void Render(int32 W, int32 H, TArray<FLinearColor>& Out, TBitArray<>* Rows = nullptr);   // stage fitted to W x H (whole stage shown); Rows: as FSwf::Render
	FBox2f ScreenBox(const FString& Path, int32 W, int32 H) const;   // where a clip ("a/b/c") lands in a Render of W x H, pixels (invalid: not found or empty)
	FSwf::FInst* Find(const FString& Path) const;
	FString Value(const FString& Path) const;            // check: a script value by dotted path from _root, as text
	TArray<TPair<FString, TArray<FString>>> GameCalls;   // what the code asked the game (ExternalInterface.call: name, arguments as text)
	TMap<FString, int32> NotRun;                         // check: opcodes, built-ins and calls the code used that are not built
	TArray<FString> Traces;                              // the code's trace() lines
	bool bTraceCalls = false;                            // check: every method call's name into Traces too
	int32 TraceLen = -1;                                 // check: with bTraceCalls, also each op of code blocks this many bytes long
	FVector2D Safe = {15, 15};                           // Stage.safeRect margin, stage px: the game's fSafeZoneX / Y (the game's built-in default: console getini 15, measured 2026-11-03; no ini sets it); set before Start
	struct FWordKeys : TDefaultMapHashableKeyFuncs<FString, FString, false> { static bool Matches(const FString& A, const FString& B) { return A.Equals(B, ESearchCase::CaseSensitive); } static uint32 GetKeyHash(const FString& K) { return FCrc::StrCrc32(*K); } };
	TMap<FString, FString, FDefaultSetAllocator, FWordKeys> Words;   // "$KEY" -> text (GameFiles::Translations), case counts ($CREDITS and $Credits are both in translate_english.txt): a text set to a known "$KEY" shows the word (Scaleform translator; when it runs: unchecked)
	static int32 Wheel;                                  // the mouse wheel this frame (+1 up, -1 down, 0), set by the HUD once per frame: Mouse() hands it to the movie
	float DimAlpha = -1;                                 // 0..100: what a script's _alpha = 30 (the menus' fade of rows not picked) becomes; -1 = as written
	bool bDirty = true;                                 // something drawn changed since the last Render (set by the runner, cleared by Render)
	TSharedPtr<FSwf> Swf;                                // the movie playing
	TSharedPtr<struct FAsVm> Vm;
};
