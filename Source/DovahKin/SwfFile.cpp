#include "SwfFile.h"
#include "Misc/Compression.h"
#include "Algo/Reverse.h"
#include "Misc/Paths.h"

namespace
{
	struct FBits                                          // the spec's bit fields: most significant bit first; byte fields start byte aligned
	{
		const uint8* D; int64 N, P = 0; int32 Bit = 0; bool bBad = false;
		FBits(const uint8* InD, int64 InN) : D(InD), N(InN) {}
		void Align() { if (Bit) { Bit = 0; ++P; } }
		uint32 U(int32 Count)
		{
			uint32 V = 0;
			for (int32 i = 0; i < Count; ++i)
			{
				if (P >= N) { bBad = true; return V; }
				V = (V << 1) | ((D[P] >> (7 - Bit)) & 1);
				if (++Bit == 8) { Bit = 0; ++P; }
			}
			return V;
		}
		int32 S(int32 Count) { const uint32 V = U(Count); return Count && (V >> (Count - 1)) & 1 ? int32(V | (~0u << Count)) : int32(V); }
		float Fb(int32 Count) { return S(Count) / 65536.f; }
		uint8 U8() { Align(); if (P + 1 > N) { bBad = true; return 0; } return D[P++]; }
		uint16 U16() { Align(); if (P + 2 > N) { bBad = true; P = N; return 0; } const uint16 V = D[P] | (D[P + 1] << 8); P += 2; return V; }
		uint32 U32() { const uint32 Lo = U16(); return Lo | (uint32(U16()) << 16); }
		FString Str() { Align(); TArray<ANSICHAR> C; while (P < N && D[P]) C.Add(D[P++]); ++P; if (P > N) bBad = true; C.Add(0); return UTF8_TO_TCHAR(C.GetData()); }
		FColor Rgb() { const uint8 R = U8(), G = U8(), B = U8(); return FColor(R, G, B, 255); }
		FColor Rgba() { const uint8 R = U8(), G = U8(), B = U8(), A = U8(); return FColor(R, G, B, A); }
		FBox2f Rect() { Align(); const int32 Nb = U(5); const float X0 = S(Nb), X1 = S(Nb), Y0 = S(Nb), Y1 = S(Nb); Align(); return FBox2f(FVector2f(X0, Y0), FVector2f(X1, Y1)); }
		FSwf::FMat Mat()
		{
			Align(); FSwf::FMat M;
			if (U(1)) { const int32 Nb = U(5); M.A = Fb(Nb); M.D = Fb(Nb); }
			if (U(1)) { const int32 Nb = U(5); M.B = Fb(Nb); M.C = Fb(Nb); }   // RotateSkew0, RotateSkew1
			const int32 Nb = U(5); M.Tx = S(Nb); M.Ty = S(Nb);
			Align(); return M;
		}
		FSwf::FCx Cx(bool bAlpha)
		{
			Align(); FSwf::FCx X;
			const bool bAdd = U(1) != 0, bMul = U(1) != 0; const int32 Nb = U(4), K = bAlpha ? 4 : 3;
			if (bMul) for (int32 i = 0; i < K; ++i) X.Mul[i] = S(Nb) / 256.f;
			if (bAdd) for (int32 i = 0; i < K; ++i) X.Add[i] = S(Nb);
			Align(); return X;
		}
	};

	FSwf::FFill Fill(FBits& B, int32 Shape)
	{
		FSwf::FFill F; F.Type = B.U8();
		if (F.Type == 0) F.Color = Shape >= 3 ? B.Rgba() : B.Rgb();
		else if (F.Type == 0x10 || F.Type == 0x12 || F.Type == 0x13)
		{
			F.M = B.Mat();
			const uint8 H = B.U8();                       // spread 2, interpolation 2, count 4
			for (int32 i = 0; i < (H & 15); ++i) { const uint8 R = B.U8(); F.Grad.Add({R, Shape >= 3 ? B.Rgba() : B.Rgb()}); }
			if (F.Type == 0x13) B.U16();                  // focal point (FIXED8)
		}
		else if (F.Type >= 0x40 && F.Type <= 0x43) { F.Bitmap = B.U16(); F.M = B.Mat(); }
		else B.bBad = true;
		return F;
	}

	void Styles(FBits& B, int32 Shape, FSwf::FShape& S)
	{
		int32 Nf = B.U8(); if (Nf == 0xFF && Shape >= 2) Nf = B.U16();
		for (int32 i = 0; i < Nf && !B.bBad; ++i) S.Fills.Add(Fill(B, Shape));
		int32 Nl = B.U8(); if (Nl == 0xFF) Nl = B.U16();
		for (int32 i = 0; i < Nl && !B.bBad; ++i)
		{
			FSwf::FLine L; L.Width = B.U16();
			if (Shape < 4) L.Color = Shape >= 3 ? B.Rgba() : B.Rgb();
			else
			{
				B.U(2); const int32 Join = B.U(2); const bool bFill = B.U(1) != 0; B.U(11);   // start cap, join, has fill, 3 flags, 5 reserved, no close, end cap
				if (Join == 2) B.U16();                   // miter limit
				if (bFill) L.Color = Fill(B, Shape).Color; else L.Color = B.Rgba();
			}
			S.Lines.Add(L);
		}
	}

	void Edges(FBits& B, int32 N, FSwf::FShape& S);

	void Shape(FBits& B, int32 N, FSwf::FShape& S)     // DefineShape N (1..4) after the id
	{
		S.Bounds = B.Rect();
		if (N == 4) { B.Rect(); B.U8(); }                 // edge bounds, flags
		Styles(B, N, S);
		Edges(B, N, S);
	}

	void Edges(FBits& B, int32 N, FSwf::FShape& S)     // the shape records, to the end record (a font glyph is only these)
	{
		int32 Fb = B.U(4), Lb = B.U(4), FillBase = 0, LineBase = 0, F0 = 0, F1 = 0, Ln = 0;
		FVector2f At(0, 0);
		while (!B.bBad)
		{
			if (B.U(1) == 0)
			{
				const uint32 Fl = B.U(5);                 // new styles, line, fill1, fill0, move
				if (Fl == 0) break;
				if (Fl & 1) { const int32 Nb = B.U(5); At.X = B.S(Nb); At.Y = B.S(Nb); }
				if (Fl & 2) { const int32 V = B.U(Fb); F0 = V ? V + FillBase : 0; }
				if (Fl & 4) { const int32 V = B.U(Fb); F1 = V ? V + FillBase : 0; }
				if (Fl & 8) { const int32 V = B.U(Lb); Ln = V ? V + LineBase : 0; }
				if (Fl & 16) { FillBase = S.Fills.Num(); LineBase = S.Lines.Num(); Styles(B, N, S); Fb = B.U(4); Lb = B.U(4); F0 = F1 = Ln = 0; }   // indexes count from the new tables
				continue;
			}
			FSwf::FEdge E; E.Fill0 = F0; E.Fill1 = F1; E.Line = Ln; E.From = At;
			const bool bStraight = B.U(1) != 0; const int32 Nb = B.U(4) + 2;
			if (bStraight)
			{
				if (B.U(1)) { At.X += B.S(Nb); At.Y += B.S(Nb); }
				else if (B.U(1)) At.Y += B.S(Nb); else At.X += B.S(Nb);
				E.Ctrl = At;
			}
			else { E.bCurve = true; At.X += B.S(Nb); At.Y += B.S(Nb); E.Ctrl = At; At.X += B.S(Nb); At.Y += B.S(Nb); }
			E.To = At; S.Edges.Add(E);
		}
		B.Align();
	}

	FSwf::FPlace Place(FBits& B, int32 Kind, int64 End)   // Kind 2 = PlaceObject2, 3 = PlaceObject3
	{
		FSwf::FPlace P; const uint8 F = B.U8(), F2 = Kind == 3 ? B.U8() : 0;
		P.Depth = B.U16();
		if (Kind == 3 && ((F2 & 8) || ((F2 & 16) && (F & 2)))) B.Str();   // class name
		P.bMove = (F & 1) != 0;
		if ((P.bChar = (F & 2) != 0)) P.Char = B.U16();
		if ((P.bMatrix = (F & 4) != 0)) P.M = B.Mat();
		if ((P.bCx = (F & 8) != 0)) P.Cx = B.Cx(true);
		if ((P.bRatio = (F & 16) != 0)) P.Ratio = B.U16();
		if ((P.bName = (F & 32) != 0)) P.Name = B.Str();
		if ((P.bClip = (F & 64) != 0)) P.ClipDepth = B.U16();
		if (Kind == 3 && (F2 & 1))                         // filters: their sizes (spec: FILTERLIST); kept only to reach the blend mode
		{
			const int32 Nf = B.U8();
			for (int32 i = 0; i < Nf && !B.bBad; ++i)
			{
				const uint8 Id = B.U8(); int64 Skip = 0;
				if (Id == 0) Skip = 23; else if (Id == 1) Skip = 9; else if (Id == 2) Skip = 15; else if (Id == 3) Skip = 27;
				else if (Id == 4 || Id == 7) { const int32 Nc = B.U8(); Skip = 5 * Nc + 19; }
				else if (Id == 5) { const int32 X = B.U8(), Y = B.U8(); Skip = 8 + 4 * X * Y + 5; }
				else if (Id == 6) Skip = 80; else B.bBad = true;
				B.P += Skip;
			}
		}
		if (Kind == 3 && (F2 & 2)) P.Blend = B.U8();
		if (Kind == 3 && (F2 & 4)) B.U8();                 // cache as bitmap
		if (Kind == 3 && (F2 & 0x20)) { B.U8(); B.Rgba(); }   // visible, background colour
		if (F & 0x80)                                      // clip actions (spec: CLIPACTIONS, SWF 6+ flags 32 bits): kept the initialize + construct code (component settings)
		{
			B.U16(); B.U32();
			while (!B.bBad && B.P < End)
			{
				const uint32 Ev = B.U32(); if (!Ev) break;
				const int64 Size = B.U32(), At = B.P;
				if (Ev & 0x20000) B.U8();                  // key press: its key code (counted in Size)
				if (Ev & (0x200 | 0x40000) && At + Size <= End) P.Init.Append(B.D + B.P, int32(At + Size - B.P));   // initialize 0x200, construct 0x40000
				B.P = At + Size;
			}
		}
		B.P = End;
		return P;
	}
}

bool FSwf::Load(const TArray<uint8>& In, FString& Error)
{
	if (In.Num() < 8) { Error = TEXT("too short"); return false; }
	const uint8 S0 = In[0]; Version = In[3];
	const uint32 Len = In[4] | (In[5] << 8) | (In[6] << 16) | (uint32(In[7]) << 24);
	TArray<uint8> D;
	if (((S0 == 'C' || S0 == 'F') && In[1] == 'W' && In[2] == 'S') || ((S0 == 'C' || S0 == 'G') && In[1] == 'F' && In[2] == 'X'))   // FWS / CWS (zlib); Scaleform GFX / CFX
	{
		if (S0 == 'C')
		{
			bool bOk = false;
			for (const int32 Extra : {0, 8})                // interface\fonts_pl.swf: its header length is 8 short of the unpacked bytes
			{
				D.SetNumUninitialized(Len + Extra); FMemory::Memcpy(D.GetData(), In.GetData(), 8);
				if ((bOk = FCompression::UncompressMemory(NAME_Zlib, D.GetData() + 8, Len + Extra - 8, In.GetData() + 8, In.Num() - 8))) break;
			}
			if (!bOk) { Error = TEXT("zlib"); return false; }
		}
		else if (In.Num() == int32(Len)) D = In; else { Error = FString::Printf(TEXT("length %d, header says %u"), In.Num(), Len); return false; }
	}
	else { Error = TEXT("not a swf"); return false; }
	FBits B(D.GetData(), D.Num()); B.P = 8;
	Stage = B.Rect(); B.U8(); FrameRate = B.U8(); B.U16();   // frame rate 8.8 (whole part kept), frame count

	TFunction<void(FSprite&, int64, uint16)> Tags = [&](FSprite& Sp, int64 End, uint16 Owner)
	{
		Sp.Frames.SetNum(1);
		while (B.P < End && !B.bBad)
		{
			const uint16 H = B.U16(); const int32 T = H >> 6; int64 L = H & 63;
			if (L == 63) L = B.U32();
			const int64 Body = B.P, Stop = Body + L;
			if (Stop > End) { Problems.Add(FString::Printf(TEXT("tag %d at %lld runs past its end"), T, Body)); B.P = End; return; }
			static const TMap<int32, const TCHAR*> Names = {{0, TEXT("End")}, {1, TEXT("ShowFrame")}, {2, TEXT("DefineShape")}, {9, TEXT("SetBackgroundColor")}, {12, TEXT("DoAction")},
				{20, TEXT("DefineBitsLossless")}, {22, TEXT("DefineShape2")}, {26, TEXT("PlaceObject2")}, {28, TEXT("RemoveObject2")}, {32, TEXT("DefineShape3")}, {36, TEXT("DefineBitsLossless2")},
				{37, TEXT("DefineEditText")}, {39, TEXT("DefineSprite")}, {43, TEXT("FrameLabel")}, {56, TEXT("ExportAssets")}, {59, TEXT("DoInitAction")}, {70, TEXT("PlaceObject3")},
				{71, TEXT("ImportAssets2")}, {83, TEXT("DefineShape4")}};
			const TCHAR* const* Nm = Names.Find(T); TagCount.FindOrAdd(Nm ? FString(*Nm) : FString::Printf(TEXT("tag %d"), T))++;
			bool bExact = true;                          // the tag must be read to its last byte
			switch (T)
			{
			case 0: B.P = Stop; return;
			case 1: Sp.Frames.AddDefaulted(); break;
			case 9: Background = B.Rgb(); break;
			case 2: case 22: case 32: case 83: { const uint16 Id = B.U16(); Shape(B, T == 2 ? 1 : T == 22 ? 2 : T == 32 ? 3 : 4, Shapes.Add(Id)); break; }
			case 20: case 36:
			{
				const uint16 Id = B.U16(); const uint8 Fmt = B.U8(); FBitmap& Bm = Bitmaps.Add(Id); Bm.W = B.U16(); Bm.H = B.U16();
				const int32 Pal = Fmt == 3 ? B.U8() + 1 : 0, Px = (T == 36 ? 4 : 3), Row = Fmt == 3 ? Align(Bm.W, 4) : Bm.W * 4;
				const int64 Raw = int64(Pal) * Px + int64(Row) * Bm.H;
				TArray<uint8> U; U.SetNumUninitialized(Raw);
				if ((Fmt != 3 && Fmt != 5) || !FCompression::UncompressMemory(NAME_Zlib, U.GetData(), Raw, D.GetData() + B.P, Stop - B.P)) { Problems.Add(FString::Printf(TEXT("bitmap %d: format %d not read"), Id, Fmt)); B.P = Stop; break; }
				Bm.Pixels.SetNum(Bm.W * Bm.H);
				for (int32 y = 0; y < Bm.H; ++y)
					for (int32 x = 0; x < Bm.W; ++x)
					{
						const uint8* C = Fmt == 3 ? U.GetData() + U[Pal * Px + y * Row + x] * Px : U.GetData() + (y * Row + x * 4);
						FColor& O = Bm.Pixels[y * Bm.W + x];
						if (Fmt == 3) O = FColor(C[0], C[1], C[2], Px == 4 ? C[3] : 255);
						else if (T == 36 && C[0]) O = FColor(FMath::Min(255, C[1] * 255 / C[0]), FMath::Min(255, C[2] * 255 / C[0]), FMath::Min(255, C[3] * 255 / C[0]), C[0]);   // ARGB, colour times alpha
						else O = FColor(C[1], C[2], C[3], T == 36 ? 0 : 255);
					}
				B.P = Stop; break;
			}
			case 37:
			{
				const uint16 Id = B.U16(); FText& X = Texts.Add(Id); X.Bounds = B.Rect();
				const uint8 F1 = B.U8(), F2 = B.U8(); X.bHtml = (F2 & 2) != 0;
				if (F1 & 1) X.Font = B.U16();
				if (F2 & 0x80) B.Str();                  // font class
				if (F1 & 1) X.Height = B.U16();
				if (F1 & 4) X.Color = B.Rgba();
				if (F1 & 2) B.U16();                      // max length
				if (F2 & 0x20) { X.Align = B.U8(); B.U16(); B.U16(); B.U16(); B.U16(); }   // margins, indent, leading
				X.Var = B.Str();
				if (F1 & 0x80) X.Initial = B.Str();
				break;
			}
			case 39:
			{
				const uint16 Id = B.U16(); FSprite& Child = Sprites.Add(Id); Child.FrameCount = B.U16();
				Tags(Child, Stop, Id);
				if (Child.Frames.Num() - 1 != Child.FrameCount) Problems.Add(FString::Printf(TEXT("sprite %d: %d frames shown, header says %d"), Id, Child.Frames.Num() - 1, Child.FrameCount));
				break;
			}
			case 26: case 70: { const FPlace P = Place(B, T == 26 ? 2 : 3, Stop); Sp.Frames.Last().Add(P); if (P.bChar && !Defined(P.Char)) Problems.Add(FString::Printf(TEXT("frame %d places %d, not defined"), Sp.Frames.Num() - 1, P.Char)); bExact = false; break; }
			case 5: { FPlace P; P.bRemove = true; B.U16(); P.Depth = B.U16(); Sp.Frames.Last().Add(P); break; }
			case 28: { FPlace P; P.bRemove = true; P.Depth = B.U16(); Sp.Frames.Last().Add(P); break; }
			case 43: Sp.Labels.Add(B.Str(), Sp.Frames.Num() - 1); B.P = Stop; break;   // (an anchor flag may follow)
			case 12: Sp.Actions.Add({Sp.Frames.Num() - 1, TArray<uint8>(D.GetData() + Body, L)}); B.P = Stop; break;
			case 59: { const uint16 Id = B.U16(); InitActions.Add({Id, TArray<uint8>(D.GetData() + B.P, Stop - B.P)}); B.P = Stop; break; }
			case 56: { const int32 N = B.U16(); for (int32 i = 0; i < N; ++i) { const uint16 Id = B.U16(); Exports.Add(B.Str(), Id); } break; }
			case 71: { const FString Url = B.Str(); B.U8(); B.U8(); const int32 N = B.U16(); for (int32 i = 0; i < N; ++i) { const uint16 Id = B.U16(); Imports.Add(Id, B.Str()); ImportFrom.Add(Id, Url); } break; }
			case 48: case 75:                                // DefineFont2 / 3 (spec: "Fonts and Text"); kerning not read
			{
				const uint16 Id = B.U16(); FFont& F = Fonts.Add(Id); F.Flags = B.U8(); B.U8();   // flags, language
				const int32 Nl = B.U8(); TArray<ANSICHAR> Fn; for (int32 i = 0; i < Nl; ++i) if (const uint8 C = B.U8()) Fn.Add(C);
				Fn.Add(0); F.Name = UTF8_TO_TCHAR(Fn.GetData()); F.Em = T == 75 ? 1024 * 20 : 1024;
				const int32 Ng = B.U16(); const bool bWide = (F.Flags & 8) != 0; const int64 Base = B.P;
				TArray<uint32> Off; for (int32 i = 0; i < Ng; ++i) Off.Add(bWide ? B.U32() : B.U16());
				const uint32 CodeOff = bWide ? B.U32() : B.U16();
				for (int32 i = 0; i < Ng && !B.bBad; ++i)
				{
					FShape& G = F.Glyphs.AddDefaulted_GetRef(); G.Fills.AddDefaulted(); G.Fills[0].Color = FColor::White;   // style 1 = the text's colour (DrawText)
					B.P = Base + Off[i]; Edges(B, 1, G);
				}
				B.P = Base + CodeOff;
				for (int32 i = 0; i < Ng; ++i) F.ByCode.Add((F.Flags & 4) ? B.U16() : B.U8(), i);
				if (F.Flags & 0x80) { F.Ascent = B.U16(); F.Descent = B.U16(); F.Leading = int16(B.U16()); for (int32 i = 0; i < Ng; ++i) F.Advance.Add(int16(B.U16())); }
				B.P = Stop; bExact = false; break;           // bounds and kerning tables after the advances: not kept
			}
			case 10: case 34: case 7: case 46: case 84: Others.Add(B.U16()); B.P = Stop; break;   // DefineFont 1, buttons, morph shapes
			default: B.P = Stop; bExact = false; break;
			}
			B.Align();
			if (bExact && B.P != Stop && !B.bBad) Problems.Add(FString::Printf(TEXT("tag %d (sprite %d) read %lld of %lld bytes"), T, Owner, B.P - Body, L));
			if (B.bBad) { Problems.Add(FString::Printf(TEXT("tag %d (sprite %d) ran out of bytes"), T, Owner)); B.bBad = false; }
			B.P = Stop;
		}
	};
	Tags(Root, D.Num(), 0);
	return true;
}

FSwf::FMat FSwf::Mul(const FMat& P, const FMat& C)
{
	FMat R;
	R.A = P.A * C.A + P.C * C.B; R.B = P.B * C.A + P.D * C.B;
	R.C = P.A * C.C + P.C * C.D; R.D = P.B * C.C + P.D * C.D;
	R.Tx = P.A * C.Tx + P.C * C.Ty + P.Tx; R.Ty = P.B * C.Tx + P.D * C.Ty + P.Ty;
	return R;
}

int32 FSwf::Frames(const FInst& I) const
{
	const FSprite* Sp = I.Char ? Sprites.Find(I.Char) : &Root;
	return Sp ? FMath::Max(1, Sp->Frames.Num() - 1) : 1;   // the last entry is the empty frame after the final ShowFrame
}

void FSwf::GoTo(FInst& I, int32 Frame, TArray<FInst*>* Born, TArray<TPair<FInst*, int32>>* Entered) const
{
	const FSprite* Sp = I.Char ? Sprites.Find(I.Char) : &Root;   // char 0 = the main timeline
	if (!Sp) return;
	Frame = FMath::Clamp(Frame, 0, Frames(I) - 1);
	if (Frame == I.Frame) return;
	struct FWant { int32 Depth; FPlace P; };             // the timeline's own list at Frame (replayed from frame 0)
	TArray<FWant> Want;
	for (int32 f = 0; f <= Frame && f < Sp->Frames.Num(); ++f)
		for (const FPlace& P : Sp->Frames[f])
		{
			const int32 D = int32(P.Depth) - 16384;
			FWant* At = Want.FindByPredicate([D](const FWant& W) { return W.Depth == D; });
			if (P.bRemove) { if (At) Want.RemoveAt(At - Want.GetData()); continue; }
			if (!P.bMove || !At) { if (At) Want.RemoveAt(At - Want.GetData()); FPlace N; N.Char = P.Char; N.Init = P.Init; At = &Want.Add_GetRef({D, N}); }
			else if (P.bChar && P.Char != At->P.Char) { At->P = FPlace(); At->P.Char = P.Char; }
			if (P.bMatrix) At->P.M = P.M;
			if (P.bCx) At->P.Cx = P.Cx;
			if (P.bName) At->P.Name = P.Name;
			if (P.bClip) At->P.ClipDepth = P.ClipDepth;
		}
	TArray<TSharedPtr<FInst>> Now;
	for (const TSharedPtr<FInst>& K : I.Kids) if (K->bScriptMade) Now.Add(K);   // made by a script: the timeline leaves it
	for (const FWant& W : Want)
	{
		const TSharedPtr<FInst>* Old = I.Kids.FindByPredicate([&](const TSharedPtr<FInst>& K) { return !K->bScriptMade && K->Depth == W.Depth && K->Char == W.P.Char && K->Name == W.P.Name; });
		TSharedPtr<FInst> N = Old ? *Old : MakeShared<FInst>();   // the same thing stays (and keeps its own frame)
		if (!Old) { N->Depth = W.Depth; N->Char = W.P.Char; N->Name = W.P.Name; N->Init = W.P.Init; N->Parent = &I; if (Born) Born->Add(N.Get()); }
		if (!N->bMoved) { N->M = W.P.M; N->Cx = W.P.Cx; }
		N->ClipDepth = W.P.ClipDepth;
		Now.Add(N);
	}
	Now.Sort([](const TSharedPtr<FInst>& A, const TSharedPtr<FInst>& B) { return A->Depth < B->Depth; });
	I.Kids = MoveTemp(Now); I.Frame = Frame;
	if (Entered) Entered->Add({&I, Frame});
	for (const TSharedPtr<FInst>& K : I.Kids) if (K->Frame < 0 && Sprites.Contains(K->Char)) GoTo(*K, 0, Born, Entered);
}

FSwf::FInst* FSwf::Find(FInst& I, const FString& Path) const
{
	FString Head, Rest; if (!Path.Split(TEXT("/"), &Head, &Rest)) Head = Path;
	for (const TSharedPtr<FInst>& K : I.Kids) if (K->Name == Head) return Rest.IsEmpty() ? K.Get() : Find(*K, Rest);
	return nullptr;
}

int32 FSwf::Label(const FInst& I, const FString& Name) const
{
	const FSprite* Sp = I.Char ? Sprites.Find(I.Char) : &Root;
	const int32* F = Sp ? Sp->Labels.Find(Name) : nullptr;
	return F ? *F : -1;
}

namespace
{
	struct FSeg { FVector2f A, B; };

	void Flatten(const FSwf::FEdge& E, const FSwf::FMat& M, TArray<FSeg>& Out)
	{
		const FVector2f A = M.Apply(E.From), C = M.Apply(E.Ctrl), B = M.Apply(E.To);
		if (!E.bCurve) { Out.Add({A, B}); return; }
		const int32 N = FMath::Clamp(int32(((C - A).Size() + (B - C).Size()) / 3), 2, 32);
		FVector2f P = A;
		for (int32 i = 1; i <= N; ++i) { const float T = float(i) / N, U = 1 - T; const FVector2f Q = U * U * A + 2 * U * T * C + T * T * B; Out.Add({P, Q}); P = Q; }
	}

	// Even-odd coverage of the segments (4 rows a pixel, exact span ends), max-merged into Cov over Box (pixels).
	void Cover(const TArray<FSeg>& Segs, const FIntRect& Box, TArray<float>& Cov)
	{
		const int32 Bw = Box.Width();
		TArray<float> Xs; TArray<float> Row; Row.SetNumZeroed(Bw);
		float Lo = FLT_MAX, Hi = -FLT_MAX; for (const FSeg& S : Segs) { Lo = FMath::Min3(Lo, S.A.Y, S.B.Y); Hi = FMath::Max3(Hi, S.A.Y, S.B.Y); }
		for (int32 y = FMath::Max(Box.Min.Y, FMath::FloorToInt(Lo)); y < FMath::Min(Box.Max.Y, FMath::CeilToInt(Hi) + 1); ++y)
		{
			bool bAny = false;
			for (int32 k = 0; k < 4; ++k)
			{
				const float Sy = y + (k + 0.5f) / 4; Xs.Reset();
				for (const FSeg& S : Segs) if ((S.A.Y <= Sy) != (S.B.Y <= Sy)) Xs.Add(S.A.X + (Sy - S.A.Y) / (S.B.Y - S.A.Y) * (S.B.X - S.A.X));
				Xs.Sort();
				for (int32 i = 0; i + 1 < Xs.Num(); i += 2)
				{
					const float X0 = FMath::Clamp(Xs[i], float(Box.Min.X), float(Box.Max.X)), X1 = FMath::Clamp(Xs[i + 1], float(Box.Min.X), float(Box.Max.X));
					for (int32 x = FMath::FloorToInt(X0); x < FMath::CeilToInt(X1) && x < Box.Max.X; ++x) { Row[x - Box.Min.X] += 0.25f * (FMath::Min(X1, x + 1.f) - FMath::Max(X0, float(x))); bAny = true; }
				}
			}
			if (!bAny) continue;
			for (int32 x = 0; x < Bw; ++x) if (Row[x] > 0) { float& C = Cov[(y - Box.Min.Y) * Bw + x]; C = FMath::Min(1.f, FMath::Max(C, Row[x])); Row[x] = 0; }
		}
	}

	FLinearColor Tint(const FColor& C, const FSwf::FCx& X)   // colour transform, then colour times alpha (sRGB values, as Flash blends)
	{
		const float V[4] = {float(C.R), float(C.G), float(C.B), float(C.A)}; float O[4];
		for (int32 i = 0; i < 4; ++i) O[i] = FMath::Clamp(V[i] * X.Mul[i] + X.Add[i], 0.f, 255.f) / 255.f;
		return FLinearColor(O[0] * O[3], O[1] * O[3], O[2] * O[3], O[3]);
	}

	FSwf::FMat Inverse(const FSwf::FMat& M)
	{
		const float Det = M.A * M.D - M.B * M.C; FSwf::FMat R;
		if (FMath::Abs(Det) < 1e-12f) { R.A = R.D = 0; return R; }
		R.A = M.D / Det; R.B = -M.B / Det; R.C = -M.C / Det; R.D = M.A / Det;
		R.Tx = -(R.A * M.Tx + R.C * M.Ty); R.Ty = -(R.B * M.Tx + R.D * M.Ty);
		return R;
	}
}

void FSwf::DrawShape(const FShape& S, const FMat& M, const FCx& Cx, int32 W, int32 H, TArray<FLinearColor>& Out) const
{
	auto Paint = [&](const TArray<FSeg>& Segs, const FFill* F, const FColor& Solid)
	{
		if (Segs.IsEmpty()) return;
		FBox2f Bx(ForceInit); for (const FSeg& Sg : Segs) { Bx += Sg.A; Bx += Sg.B; }
		const FIntRect Box(FMath::Max(0, FMath::FloorToInt(Bx.Min.X)), FMath::Max(0, FMath::FloorToInt(Bx.Min.Y)), FMath::Min(W, FMath::CeilToInt(Bx.Max.X) + 1), FMath::Min(H, FMath::CeilToInt(Bx.Max.Y) + 1));
		if (Box.Width() <= 0 || Box.Height() <= 0) return;
		Mark(Out, Box.Min.Y, Box.Max.Y);
		TArray<float> Cov; Cov.SetNumZeroed(Box.Width() * Box.Height());
		Cover(Segs, Box, Cov);
		const FBitmap* Bm = F && F->Type >= 0x40 ? Bitmaps.Find(F->Bitmap) : nullptr;
		const FMat Inv = F && F->Type != 0 ? Inverse(Mul(M, F->M)) : FMat();   // pixels -> gradient square (-16384..16384) / bitmap pixels
		const FLinearColor Flat = Tint(Solid, Cx);
		for (int32 y = Box.Min.Y; y < Box.Max.Y; ++y)
			for (int32 x = Box.Min.X; x < Box.Max.X; ++x)
			{
				const float C = Cov[(y - Box.Min.Y) * Box.Width() + (x - Box.Min.X)];
				if (C <= 0) continue;
				FLinearColor Px = Flat;
				if (F && F->Type != 0)
				{
					const FVector2f G = Inv.Apply(FVector2f(x + 0.5f, y + 0.5f));
					if (Bm && Bm->W && Bm->H)
					{
						const bool bClamp = F->Type == 0x41 || F->Type == 0x43;
						int32 U = FMath::FloorToInt(G.X), V = FMath::FloorToInt(G.Y);   // ponytail: nearest pixel (Flash smooths types 0x40/0x41)
						U = bClamp ? FMath::Clamp(U, 0, Bm->W - 1) : ((U % Bm->W) + Bm->W) % Bm->W; V = bClamp ? FMath::Clamp(V, 0, Bm->H - 1) : ((V % Bm->H) + Bm->H) % Bm->H;
						Px = Tint(Bm->Pixels[V * Bm->W + U], Cx);
					}
					else if (F->Grad.Num())
					{
						const float T = FMath::Clamp(F->Type == 0x10 ? (G.X + 16384) / 32768 : G.Size() / 16384, 0.f, 1.f) * 255;   // ponytail: focal point read but drawn as radial
						int32 k = 0; while (k + 1 < F->Grad.Num() && F->Grad[k + 1].Key < T) ++k;
						const auto& G0 = F->Grad[k]; const auto& G1 = F->Grad[FMath::Min(k + 1, F->Grad.Num() - 1)];
						const float Al = G1.Key > G0.Key ? FMath::Clamp((T - G0.Key) / (G1.Key - G0.Key), 0.f, 1.f) : 0;
						Px = FMath::Lerp(Tint(G0.Value, Cx), Tint(G1.Value, Cx), T < G0.Key ? 0.f : Al);
					}
				}
				FLinearColor& O = Out[y * W + x]; Px *= C;
				O = Px + O * (1 - Px.A);
			}
	};
	TArray<FSeg> Segs;
	for (int32 f = 1; f <= S.Fills.Num(); ++f)
	{
		Segs.Reset();
		for (const FEdge& E : S.Edges) if ((E.Fill0 == f) != (E.Fill1 == f)) Flatten(E, M, Segs);   // an edge with this fill on both sides is inside it
		Paint(Segs, &S.Fills[f - 1], S.Fills[f - 1].Color);
	}
	const float Scale = FMath::Sqrt(FMath::Abs(M.A * M.D - M.B * M.C));
	for (int32 l = 1; l <= S.Lines.Num(); ++l)
	{
		const float Half = FMath::Max(0.5f, S.Lines[l - 1].Width * Scale / 2);   // hairlines: 1 pixel
		Segs.Reset(); TArray<FSeg> Line, Quad;
		for (const FEdge& E : S.Edges) if (E.Line == l) Flatten(E, M, Line);
		for (const FSeg& Sg : Line)                      // each piece as its own box (ponytail: no round joins or caps)
		{
			FVector2f Dir = Sg.B - Sg.A; if (Dir.SizeSquared() < 1e-6f) continue;
			const FVector2f Nm = FVector2f(-Dir.Y, Dir.X).GetSafeNormal() * Half;
			const FVector2f P[4] = {Sg.A + Nm, Sg.B + Nm, Sg.B - Nm, Sg.A - Nm};
			for (int32 i = 0; i < 4; ++i) Segs.Add({P[i], P[(i + 1) % 4]});
		}
		Paint(Segs, nullptr, S.Lines[l - 1].Color);      // ponytail: even-odd over all boxes at once (where two boxes cross, a gap)
	}
}

// An edit text: its text (htmlText read for <p align>, <font face size color>, <br>, entities) set in the field's font, one line
// per paragraph, from a 2-pixel gutter (spec: "the text field has a 2 pixel gutter"), baseline at the font's ascent.
// ponytail: no word wrap, letterSpacing, kerning or mixed styles in one field (the first <font> wins); "$NAME" strings translated when set (FAsVm::Tr; a key not in Words is drawn as is).
void FSwf::DrawText(const FInst& I, const FText& T, const FMat& M, const FCx& Cx, int32 W, int32 H, TArray<FLinearColor>& Out) const
{
	FString Face; float Px = T.Height / 20.f; FColor Col = T.Color; int32 Align = T.Align;
	TArray<FString> Lines{FString()};
	if (!T.bHtml) { I.Text.Replace(TEXT("\r\n"), TEXT("\n")).Replace(TEXT("\r"), TEXT("\n")).ParseIntoArray(Lines, TEXT("\n"), false); if (!Lines.Num()) Lines.Add(FString()); }
	else
		for (int32 i = 0; i < I.Text.Len(); ++i)
		{
			const TCHAR C = I.Text[i];
			if (C == '<')
			{
				const int32 E = I.Text.Find(TEXT(">"), ESearchCase::CaseSensitive, ESearchDir::FromStart, i); if (E < 0) break;
				const FString Tag = I.Text.Mid(i + 1, E - i - 1); i = E;
				auto Attr = [&Tag](const TCHAR* A) { const int32 P = Tag.Find(FString(A) + TEXT("=\"")); if (P < 0) return FString(); const int32 S = P + FCString::Strlen(A) + 2; const int32 Q = Tag.Find(TEXT("\""), ESearchCase::CaseSensitive, ESearchDir::FromStart, S); return Q < 0 ? FString() : Tag.Mid(S, Q - S); };
				const FString Name = Tag.Left(Tag.Find(TEXT(" ")) < 0 ? Tag.Len() : Tag.Find(TEXT(" "))).ToLower();
				if (Name == TEXT("br") || Name == TEXT("br/") || (Name == TEXT("/p") && I.Text.Find(TEXT("<p"), ESearchCase::IgnoreCase, ESearchDir::FromStart, i) >= 0)) Lines.AddDefaulted();
				else if (Name == TEXT("p")) { const FString A = Attr(TEXT("align")); if (A == TEXT("right")) Align = 1; else if (A == TEXT("center")) Align = 2; else if (A == TEXT("left")) Align = 0; }
				else if (Name == TEXT("font") && Face.IsEmpty())
				{
					Face = Attr(TEXT("face")); if (const FString S = Attr(TEXT("size")); !S.IsEmpty()) Px = FCString::Atof(*S);
					if (const FString S = Attr(TEXT("color")); S.Len() == 7) Col = FColor(FParse::HexDigit(S[1]) * 16 + FParse::HexDigit(S[2]), FParse::HexDigit(S[3]) * 16 + FParse::HexDigit(S[4]), FParse::HexDigit(S[5]) * 16 + FParse::HexDigit(S[6]), Col.A);
				}
			}
			else if (C == '&')
			{
				static const TPair<const TCHAR*, TCHAR> Ent[] = {{TEXT("&lt;"), '<'}, {TEXT("&gt;"), '>'}, {TEXT("&amp;"), '&'}, {TEXT("&quot;"), '"'}, {TEXT("&apos;"), '\''}, {TEXT("&nbsp;"), ' '}};
				bool bHit = false;
				for (const auto& En : Ent) if (I.Text.Mid(i, FCString::Strlen(En.Key)) == En.Key) { Lines.Last().AppendChar(En.Value); i += FCString::Strlen(En.Key) - 1; bHit = true; break; }
				if (!bHit) Lines.Last().AppendChar(C);
			}
			else Lines.Last().AppendChar(C);
		}
	const FFont* F = nullptr;
	if (!Face.IsEmpty()) if (const TSharedPtr<const FFont>* N = NamedFonts.Find(Face)) F = N->Get();
	if (!F) if (const FString* Im = Imports.Find(T.Font)) if (const TSharedPtr<const FFont>* N = NamedFonts.Find(*Im)) F = N->Get();
	if (!F) F = Fonts.Find(T.Font);
	if (F && F->Glyphs.IsEmpty()) if (const TSharedPtr<const FFont>* N = NamedFonts.Find(F->Name)) F = N->Get();   // a font named here with no glyphs (e.g. $EverywhereMediumFont): the linked one of that name
	if (!F || F->Glyphs.IsEmpty()) { static TSet<FString> Told; const FString Tk = FString::Printf(TEXT("%s%d"), *I.Name, T.Font); if (!Told.Contains(Tk)) { Told.Add(Tk); UE_LOG(LogTemp, Display, TEXT("swf text %s: font %d (%s) has no glyphs, face \"%s\": not drawn"), *I.Name, T.Font, F ? *F->Name : TEXT("not found"), *Face); } return; }   // check
	const float S = Px * 20 / F->Em, Gut = 40;                                    // font units -> twips; gutter 2 px
	FCx Tc = Cx; const uint8 Ch[4] = {Col.R, Col.G, Col.B, Col.A};
	for (int32 c = 0; c < 4; ++c) Tc.Mul[c] = Cx.Mul[c] * Ch[c] / 255.f;      // glyphs are white: white x colour, then the field's own colour change
	float Y = T.Bounds.Min.Y + Gut + F->Ascent * S;
	for (const FString& L : Lines)
	{
		float Wd = 0;
		for (const TCHAR C : L) if (const int32* G = F->ByCode.Find(C)) Wd += F->Advance.IsValidIndex(*G) ? F->Advance[*G] * S : 0;
		float X = Align == 1 ? T.Bounds.Max.X - Gut - Wd : Align == 2 ? (T.Bounds.Min.X + T.Bounds.Max.X - Wd) / 2 : T.Bounds.Min.X + Gut;
		for (const TCHAR C : L)
		{
			const int32* G = F->ByCode.Find(C); if (!G) continue;
			FMat Gm; Gm.A = Gm.D = S; Gm.Tx = X; Gm.Ty = Y;
			DrawShape(F->Glyphs[*G], Mul(M, Gm), Tc, W, H, Out);
			X += F->Advance.IsValidIndex(*G) ? F->Advance[*G] * S : 0;
		}
		Y += (F->Ascent + F->Descent + F->Leading) * S;
	}
}

void FSwf::LinkFonts(const FString& FontConfig, TFunctionRef<bool(const FString&, TArray<uint8>&)> Read, TArray<FString>& Log)
{
	TMap<FString, TSharedPtr<const FFont>> Real; TMap<FString, FString> Map;
	TArray<FString> Lines; FontConfig.ParseIntoArrayLines(Lines);
	for (FString L : Lines)
	{
		L.TrimStartAndEndInline();
		TArray<FString> Q; FString Cur; bool bIn = false;                         // the "quoted" words of the line
		for (const TCHAR C : L) { if (C == '"') { if (bIn) Q.Add(Cur); Cur.Reset(); bIn = !bIn; } else if (bIn) Cur.AppendChar(C); }
		if (L.StartsWith(TEXT("fontlib")) && Q.Num())
		{
			TArray<uint8> Bytes; FSwf Lib; FString E;
			if (!Read(Q[0].ToLower(), Bytes) || !Lib.Load(Bytes, E)) { Log.Add(FString::Printf(TEXT("fontlib %s: not read %s"), *Q[0], *E)); continue; }
			int32 N = 0; for (const TPair<uint16, FFont>& F : Lib.Fonts) if (F.Value.Glyphs.Num() && !Real.Contains(F.Value.Name)) { Real.Add(F.Value.Name, MakeShared<FFont>(F.Value)); ++N; }   // ponytail: same name twice (bold / italic): the first wins
			Log.Add(FString::Printf(TEXT("fontlib %s: %d fonts"), *Q[0], N));
		}
		else if (L.StartsWith(TEXT("map")) && Q.Num() >= 2) Map.Add(Q[0], Q[1]);
	}
	for (const TPair<FString, FString>& M : Map)
		if (const TSharedPtr<const FFont>* F = Real.Find(M.Value)) NamedFonts.Add(M.Key, *F);
		else Log.Add(FString::Printf(TEXT("font %s = %s: not in the fontlibs"), *M.Key, *M.Value));
	for (const TPair<uint16, FString>& Im : Imports) if (Map.Contains(Im.Value)) Log.Add(FString::Printf(TEXT("font %d %s -> %s%s"), Im.Key, *Im.Value, *Map[Im.Value], NamedFonts.Contains(Im.Value) ? TEXT("") : TEXT(" (missing)")));
}

// Imported sprites (OpenSky swf-display-list.md "Imported sprites"; spec: ImportAssets2): inventorymenu.swf places ItemCard_mc,
// InventoryLists_mc and BottomBar_mc from other movies. For each import URL whose characters this movie places: the source (its
// own imports merged first, at most 4 deep, each source once) is read from the folder of the importing movie, every character id
// in it moved up past ours, all of it merged in (init code first), and the placeholder id gets a copy of the exported character
// and its linkage name (so Object.registerClass finds it). Imports that are never placed (fonts: gfxfontlib) are left to LinkFonts.
static void MergeImports(FSwf& S, const FString& Path, TFunctionRef<bool(const FString&, TArray<uint8>&)> Read, TArray<FString>& Log, TSet<FString>& Done, int32 Depth)
{
	TSet<uint16> Placed;
	auto Scan = [&Placed](const FSwf::FSprite& Sp) { for (const TArray<FSwf::FPlace>& F : Sp.Frames) for (const FSwf::FPlace& P : F) if (P.bChar) Placed.Add(P.Char); };
	Scan(S.Root); for (const TPair<uint16, FSwf::FSprite>& Sp : S.Sprites) Scan(Sp.Value);
	TMap<FString, TArray<uint16>> ByUrl;
	for (const TPair<uint16, FString>& Im : S.ImportFrom) if (Placed.Contains(Im.Key)) ByUrl.FindOrAdd(Im.Value).Add(Im.Key);
	auto Top = [](const FSwf& M)                                                        // the highest character id in use
	{
		int32 T = 0;
		for (const auto& X : M.Shapes) T = FMath::Max<int32>(T, X.Key); for (const auto& X : M.Bitmaps) T = FMath::Max<int32>(T, X.Key);
		for (const auto& X : M.Sprites) T = FMath::Max<int32>(T, X.Key); for (const auto& X : M.Texts) T = FMath::Max<int32>(T, X.Key);
		for (const auto& X : M.Fonts) T = FMath::Max<int32>(T, X.Key); for (const uint16 X : M.Others) T = FMath::Max<int32>(T, X);
		for (const auto& X : M.Imports) T = FMath::Max<int32>(T, X.Key); for (const auto& X : M.Exports) T = FMath::Max<int32>(T, X.Value);
		return T;
	};
	for (const TPair<FString, TArray<uint16>>& U : ByUrl)
	{
		const FString Src = FPaths::Combine(FPaths::GetPath(Path), U.Key).Replace(TEXT("/"), TEXT("\\")).ToLower();
		if (Depth >= 4 || Done.Contains(Src)) { Log.Add(FString::Printf(TEXT("import %s: skipped (merged already, or too deep)"), *Src)); continue; }
		Done.Add(Src);
		TArray<uint8> Bytes; FSwf M; FString Err;
		if (!Read(Src, Bytes) || !M.Load(Bytes, Err)) { Log.Add(FString::Printf(TEXT("import %s: not read %s"), *Src, *Err)); continue; }
		MergeImports(M, Src, Read, Log, Done, Depth + 1);
		const int32 Off = Top(S) + 1;
		if (Top(M) + Off >= 65534) { Log.Add(FString::Printf(TEXT("import %s: too many characters to merge"), *Src)); continue; }   // 65534 / 65535: our script-made fields and clips
		auto Sh = [Off](uint16 Id) { return uint16(Id + Off); };
		for (const auto& X : M.Shapes) { FSwf::FShape C = X.Value; for (FSwf::FFill& F : C.Fills) if (F.Type >= 0x40 && F.Type <= 0x43 && F.Bitmap != 0xFFFF) F.Bitmap = Sh(F.Bitmap); S.Shapes.Add(Sh(X.Key), MoveTemp(C)); }
		for (const auto& X : M.Bitmaps) S.Bitmaps.Add(Sh(X.Key), X.Value);
		for (const auto& X : M.Sprites) { FSwf::FSprite C = X.Value; for (TArray<FSwf::FPlace>& F : C.Frames) for (FSwf::FPlace& P : F) if (P.bChar) P.Char = Sh(P.Char); S.Sprites.Add(Sh(X.Key), MoveTemp(C)); }
		for (const auto& X : M.Texts) { FSwf::FText C = X.Value; if (C.Font) C.Font = Sh(C.Font); S.Texts.Add(Sh(X.Key), C); }
		for (const auto& X : M.Fonts) S.Fonts.Add(Sh(X.Key), X.Value);
		for (const uint16 X : M.Others) S.Others.Add(Sh(X));
		for (const auto& X : M.Imports) { S.Imports.Add(Sh(X.Key), X.Value); S.ImportFrom.Add(Sh(X.Key), M.ImportFrom.FindRef(X.Key)); }   // its fonts: LinkFonts finds them by name
		for (const auto& X : M.Exports) if (!S.Exports.Contains(X.Key)) S.Exports.Add(X.Key, Sh(X.Value));
		TArray<TPair<uint16, TArray<uint8>>> Init; for (const auto& X : M.InitActions) Init.Add({Sh(X.Key), X.Value});
		S.InitActions.Insert(Init, 0);                                                     // the source's classes registered before anything of ours makes one
		int32 Bound = 0;
		for (const uint16 Id : U.Value)
		{
			const FString Name = S.Imports.FindRef(Id); const uint16* X = M.Exports.Find(Name);
			if (!X) { Log.Add(FString::Printf(TEXT("import %s: %s not exported there"), *Src, *Name)); continue; }
			const uint16 To = Sh(*X);
			if (const FSwf::FSprite* Sp = S.Sprites.Find(To)) { FSwf::FSprite C = *Sp; S.Sprites.Add(Id, MoveTemp(C)); }
			else if (const FSwf::FShape* Shp = S.Shapes.Find(To)) { FSwf::FShape C = *Shp; S.Shapes.Add(Id, MoveTemp(C)); }
			else if (const FSwf::FText* Tx = S.Texts.Find(To)) { FSwf::FText C = *Tx; S.Texts.Add(Id, C); }
			else if (const FSwf::FBitmap* Bm = S.Bitmaps.Find(To)) { FSwf::FBitmap C = *Bm; S.Bitmaps.Add(Id, MoveTemp(C)); }
			else { Log.Add(FString::Printf(TEXT("import %s: %s is a kind not copied"), *Src, *Name)); continue; }
			S.Imports.Remove(Id); S.ImportFrom.Remove(Id); S.Exports.Add(Name, Id); ++Bound;
		}
		Log.Add(FString::Printf(TEXT("import %s: %d characters merged (+%d), %d of %d placeholders bound"), *Src, Top(M), Off, Bound, U.Value.Num()));
	}
}

void FSwf::LinkImports(const FString& MoviePath, TFunctionRef<bool(const FString&, TArray<uint8>&)> Read, TArray<FString>& Log)
{
	TSet<FString> Done; Done.Add(MoviePath.ToLower());
	MergeImports(*this, MoviePath, Read, Log, Done, 0);
}

void FSwf::Draw(const FInst& I, const FMat& M, const FCx& Cx, int32 W, int32 H, TArray<FLinearColor>& Out) const
{
	if (!I.bVisible) return;
	if (const FShape* S = Shapes.Find(I.Char)) { DrawShape(*S, M, Cx, W, H, Out); return; }
	if (const FText* T = Texts.Find(I.Char)) { DrawText(I, *T, M, Cx, W, H, Out); return; }
	for (int32 i = 0; i < I.Kids.Num(); ++i)
	{
		const FInst& K = *I.Kids[i];
		FCx C; for (int32 c = 0; c < 4; ++c) { C.Mul[c] = K.Cx.Mul[c] * Cx.Mul[c]; C.Add[c] = K.Cx.Add[c] * Cx.Mul[c] + Cx.Add[c]; }
		const FMat Km = Mul(M, K.M);
		if (!K.ClipDepth) { if (C.Mul[3] > 0 || C.Add[3] > 0) Draw(K, Km, C, W, H, Out); continue; }   // fully see-through: nothing to draw
		const int32 Last = int32(K.ClipDepth) - 16384;   // a mask: its shapes' coverage cuts what sits above it, up to ClipDepth
		FBox2f Bx(ForceInit); Box(K, Km, Bx);              // worked in a buffer the size of the mask only
		const FIntRect R(FMath::Max(0, FMath::FloorToInt(Bx.Min.X)), FMath::Max(0, FMath::FloorToInt(Bx.Min.Y)), FMath::Min(W, FMath::CeilToInt(Bx.Max.X) + 1), FMath::Min(H, FMath::CeilToInt(Bx.Max.Y) + 1));
		if (!Bx.bIsValid || R.Width() <= 0 || R.Height() <= 0) { while (i + 1 < I.Kids.Num() && I.Kids[i + 1]->Depth <= Last) ++i; continue; }
		FMat Sh; Sh.Tx = -R.Min.X; Sh.Ty = -R.Min.Y;
		TArray<FLinearColor> Mask, Layer; Mask.SetNumZeroed(R.Area()); Layer.SetNumZeroed(R.Area());
		Draw(K, Mul(Sh, Km), FCx(), R.Width(), R.Height(), Mask);
		for (++i; i < I.Kids.Num() && I.Kids[i]->Depth <= Last; ++i)
		{
			const FInst& U = *I.Kids[i];
			FCx Cu; for (int32 c = 0; c < 4; ++c) { Cu.Mul[c] = U.Cx.Mul[c] * Cx.Mul[c]; Cu.Add[c] = U.Cx.Add[c] * Cx.Mul[c] + Cx.Add[c]; }
			if (Cu.Mul[3] > 0 || Cu.Add[3] > 0) Draw(U, Mul(Sh, Mul(M, U.M)), Cu, R.Width(), R.Height(), Layer);
		}
		--i;
		Mark(Out, R.Min.Y, R.Max.Y);
		for (int32 y = 0; y < R.Height(); ++y)
			for (int32 x = 0; x < R.Width(); ++x)
			{
				const int32 q = y * R.Width() + x;
				if (Mask[q].A > 0 && Layer[q].A > 0) { FLinearColor& O = Out[(y + R.Min.Y) * W + x + R.Min.X]; const FLinearColor Px = Layer[q] * Mask[q].A; O = Px + O * (1 - Px.A); }
			}
	}
}

void FSwf::Box(const FInst& I, const FMat& M, FBox2f& Out) const
{
	if (!I.bVisible) return;
	const FBox2f* B = nullptr;
	if (const FShape* S = Shapes.Find(I.Char)) B = &S->Bounds; else if (const FText* T = Texts.Find(I.Char)) B = &T->Bounds;
	if (B) { const FVector2f C[4] = {{B->Min.X, B->Min.Y}, {B->Max.X, B->Min.Y}, {B->Min.X, B->Max.Y}, {B->Max.X, B->Max.Y}}; for (const FVector2f& P : C) Out += M.Apply(P); }
	for (const TSharedPtr<FInst>& K : I.Kids) Box(*K, Mul(M, K->M), Out);
}

void FSwf::Render(const FInst& RootI, const FMat& ToPx, int32 W, int32 H, TArray<FLinearColor>& Out, TBitArray<>* InRows) const
{
	if (InRows && Out.Num() == W * H && InRows->Num() == H)   // only the rows drawn last time hold pixels: clear those (a HUD leaves most rows empty)
		for (TConstSetBitIterator<> It(*InRows); It; ++It) FMemory::Memzero(Out.GetData() + It.GetIndex() * W, W * sizeof(FLinearColor));
	else Out.Init(FLinearColor::Transparent, W * H);   // all cleared: SetNumZeroed keeps old pixels when the buffer is reused (Play's HUD kept everything ever drawn)
	if (InRows) InRows->Init(false, H);
	Rows = InRows; RowsOf = &Out;
	Draw(RootI, ToPx, FCx(), W, H, Out);
	Rows = nullptr; RowsOf = nullptr;
}

// ---------------------------------------------------------------- ActionScript 2

struct FAsVm;
struct FAsVal
{
	enum EType : uint8 { Undef, Null, Bool, Num, Str, Obj };
	EType T = Undef; bool B = false; double N = 0; FString S; TSharedPtr<FAsObj> O;
	static FAsVal Of(double V) { FAsVal R; R.T = Num; R.N = V; return R; }
	static FAsVal Of(const FString& V) { FAsVal R; R.T = Str; R.S = V; return R; }
	static FAsVal Bo(bool V) { FAsVal R; R.T = Bool; R.B = V; return R; }
	static FAsVal Of(const TSharedPtr<FAsObj>& V) { FAsVal R; if (V) { R.T = Obj; R.O = V; } else R.T = Null; return R; }
	static FAsVal Nul() { FAsVal R; R.T = Null; return R; }
};
using FAsNative = TFunction<FAsVal(FAsVm&, const FAsVal& This, const TArray<FAsVal>& Args)>;
template<typename V> struct FAsKeys : TDefaultMapHashableKeyFuncs<FString, V, false>   // AS2 names tell case apart (SWF 7 on; Skyrim's menus are v8+): FString keys ignore it by default
{
	static bool Matches(const FString& A, const FString& B) { return A.Equals(B, ESearchCase::CaseSensitive); }
	static uint32 GetKeyHash(const FString& K) { return FCrc::StrCrc32(*K); }
};
template<typename V> using TAsMap = TMap<FString, V, FDefaultSetAllocator, FAsKeys<V>>;

struct FAsObj
{
	TAsMap<FAsVal> Props;
	TArray<FString> Order;                               // property names in the order made (for..in)
	TSharedPtr<FAsObj> Proto;                            // __proto__
	bool bFunc = false; FAsNative Native;                // a function: native, or code
	const uint8* Code = nullptr; int32 Len = 0; bool bF2 = false; uint8 NRegs = 0; uint16 Flags = 0;
	TArray<TPair<uint8, FString>> Params; TArray<TSharedPtr<FAsObj>> Scope; TArray<FString> Pool; FSwf::FInst* Target = nullptr;
	TWeakPtr<FAsObj> Home;                               // the object a method was first stored on (for super)
	TWeakPtr<FSwf::FInst> Clip;                          // a movie clip's (or text field's) object
	bool bArray = false; TArray<FAsVal> Items;
	TAsMap<TPair<FAsVal, FAsVal>> GetSet;                // addProperty: getter, setter
	bool bSuper = false; FAsVal SuperCtor;
	void Put(const FString& K, const FAsVal& V) { if (!Props.Contains(K)) Order.Add(K); Props.Add(K, V); }
};

struct FAsVm
{
	TSharedPtr<FSwf> Swf; TSharedPtr<FSwf::FInst> Root; FSwfPlayer* Owner = nullptr;
	TSharedPtr<FAsObj> Global, ObjectProto, FuncProto, ArrayProto, StringProto, NumberProto, BoolProto, ClipProto, TextProto;
	TMap<uint16, FAsVal> Classes;                        // character -> its class (Object.registerClass)
	struct FTimer { int32 Id = 0; double Every = 1, Next = 0; FAsVal Fn, This, Method; TArray<FAsVal> Args; bool bOnce = false; };   // Every / Next: in TimerNow units; Method: the name, looked up when it fires
	TArray<FTimer> Timers; int32 NextTimer = 1; double Clock = 0; float FrameAcc = 0; int32 Deep = 0; int64 Ticks = 0; int32 NodesMade = 0;
	// Timers count movie ticks (OpenSky as2-input.md "Timers"); knob DK_SWF_FRAME_TIMERS=0: the old real-time ms (Helgen fallback)
	static bool FrameTimers() { static const bool b = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_SWF_FRAME_TIMERS")) != TEXT("0"); return b; }
	double TimerNow() const { return FrameTimers() ? double(Ticks) : Clock * 1000; }
	void FireTimers()                                                                    // the due ones; one set while firing waits (its Next is past now)
	{
		TArray<int32> Due; for (const FTimer& T : Timers) if (TimerNow() >= T.Next) Due.Add(T.Id);
		for (int32 Id : Due)
		{
			const int32 i = Timers.IndexOfByPredicate([Id](const FTimer& T) { return T.Id == Id; });
			if (i == INDEX_NONE) continue;                                               // cleared by an earlier callback
			const FTimer T = Timers[i];
			if (T.bOnce) Timers.RemoveAt(i); else Timers[i].Next = TimerNow() + T.Every;
			CallF(T.Method.T == FAsVal::Undef ? T.Fn : Get(T.This, ToStr(T.Method)), T.This, T.Args);
		}
	}
	struct FCtx { TArray<TSharedPtr<FAsObj>> Scope; FAsVal This; FSwf::FInst* Target = nullptr; TArray<FAsVal>* Regs = nullptr; TArray<FString> Pool; TSharedPtr<FAsObj> Act, Func; };
	TArray<FAsVal> Regs4;                                // the 4 registers of code outside DefineFunction2
	TMap<FString, TPair<FAsVal, FAsVal>> Callbacks;     // ExternalInterface.addCallback: name -> (this, function) the game may call
	TArray<FAsVal> KeyListeners; int32 KeyCode = 0; TSet<int32> KeysDown;   // Key.addListener objects; the last key (Key.getCode); keys held (Key.isDown)
	TWeakPtr<FAsObj> AskList;                            // the Array the last game call handed over (FSwfPlayer::OnListAsk, Refill)
	TArray<FAsVal> MouseListeners; FVector2f MouseAt = {0, 0}; TWeakPtr<FSwf::FInst> Hover, Pressed, Top; bool bMouseDown = false;   // Mouse.addListener objects; pointer on the stage (twips); clip under it with mouse handlers; clip pressed
	FAsVal Focus;                                        // Selection.setFocus: the focused clip

	void Miss(const FString& What) { if (Owner) Owner->NotRun.FindOrAdd(What)++; }
	void Dirty() { if (Owner) Owner->bDirty = true; }
	FString Tr(const FString& S) const
	{
		if (!Owner) return S;
		if (const FString* W = S.StartsWith(TEXT("$")) ? Owner->Words.Find(S) : nullptr) return *W;
		if (!S.StartsWith(TEXT("<"))) return S;
		FString Plain; int32 At = -1; bool bTag = false;                          // html text (hudmenu's WeightTranslated: <p><font ...>$WEIGHT</font></p>): the key is its plain text
		for (int32 i = 0; i < S.Len(); ++i) { if (S[i] == '<') bTag = true; else if (S[i] == '>') bTag = false; else if (!bTag) { if (Plain.IsEmpty()) At = i; Plain.AppendChar(S[i]); } }
		const FString* W = Plain.StartsWith(TEXT("$")) ? Owner->Words.Find(Plain) : nullptr;   // ponytail: the word is put in the first run's place (its font); keys split over tags: unchecked
		return W && S.Mid(At, Plain.Len()) == Plain ? S.Left(At) + *W + S.Mid(At + Plain.Len()) : S;
	}

	// conversions (spec: "ActionScript data types": SWF 7 rules)
	static FString NumStr(double N)
	{
		if (FMath::IsNaN(N)) return TEXT("NaN");
		if (!FMath::IsFinite(N)) return N > 0 ? TEXT("Infinity") : TEXT("-Infinity");
		if (N == FMath::RoundToDouble(N) && FMath::Abs(N) < 1e21) return FString::Printf(TEXT("%.0f"), N);   // a whole number below 1e21 in full (ECMA-262 9.8.1; OpenSky as2-runtime.md)
		const FString S = FString::Printf(TEXT("%.15g"), N);
		return FCString::Atod(*S) == N ? S : FString::Printf(TEXT("%.17g"), N);   // the shortest of the two that reads back the same (ponytail: not the spec's digit walk, exponents as C writes them)
	}
	double ToNum(const FAsVal& V)
	{
		switch (V.T)
		{
		case FAsVal::Num: return V.N;
		case FAsVal::Bool: return V.B ? 1 : 0;
		case FAsVal::Str:
		{
			const FString S = V.S.TrimStartAndEnd();
			if (S.StartsWith(TEXT("0x"))) return double(FCString::Strtoi64(*S.Mid(2), nullptr, 16));
			return !S.IsEmpty() && S.IsNumeric() ? FCString::Atod(*S) : NAN;
		}
		case FAsVal::Obj: { const FAsVal P = ToPrim(V); return P.T == FAsVal::Obj ? NAN : ToNum(P); }
		default: return NAN;
		}
	}
	FAsVal ToPrim(const FAsVal& V)                        // ECMA-262 9.1 (OpenSky as2-runtime.md "Coercions"): an object's valueOf, else its toString; never an object
	{
		if (V.T != FAsVal::Obj) return V;
		if (!V.O->Clip.IsValid() && !V.O->bFunc && !V.O->bArray)
		{
			const FAsVal F = Get(V, TEXT("valueOf"));
			if (F.T == FAsVal::Obj && F.O->bFunc) { const FAsVal R = CallF(F, V, {}); if (R.T != FAsVal::Obj) return R; }
		}
		return FAsVal::Of(ToStr(V));
	}
	FString ToStr(const FAsVal& V)
	{
		switch (V.T)
		{
		case FAsVal::Undef: return TEXT("undefined");
		case FAsVal::Null: return TEXT("null");
		case FAsVal::Bool: return V.B ? TEXT("true") : TEXT("false");
		case FAsVal::Num: return NumStr(V.N);
		case FAsVal::Str: return V.S;
		default:
			if (V.O->bArray) { TArray<FString> P; for (const FAsVal& I : V.O->Items) P.Add(I.T == FAsVal::Undef ? FString() : ToStr(I)); return FString::Join(P, TEXT(",")); }
			if (TSharedPtr<FSwf::FInst> C = V.O->Clip.Pin()) return Path(C.Get());
			if (V.O->bFunc) return TEXT("[type Function]");
			{ const FAsVal F = Get(V, TEXT("toString")); if (F.T == FAsVal::Obj && F.O->bFunc && F.O.Get() != ObjectProto->Props.FindRef(TEXT("toString")).O.Get()) return ToStr(CallF(F, V, {})); }
			return TEXT("[object Object]");
		}
	}
	static bool ToBool(const FAsVal& V)
	{
		switch (V.T) { case FAsVal::Bool: return V.B; case FAsVal::Num: return V.N != 0 && !FMath::IsNaN(V.N); case FAsVal::Str: return !V.S.IsEmpty(); case FAsVal::Obj: return true; default: return false; }
	}
	int32 ToInt(const FAsVal& V) { const double N = ToNum(V); return FMath::IsFinite(N) ? int32(int64(N)) : 0; }
	bool Eq(const FAsVal& A, const FAsVal& B)
	{
		const bool An = A.T == FAsVal::Undef || A.T == FAsVal::Null, Bn = B.T == FAsVal::Undef || B.T == FAsVal::Null;
		if (An || Bn) return An && Bn;
		if (A.T == B.T) switch (A.T) { case FAsVal::Bool: return A.B == B.B; case FAsVal::Num: return A.N == B.N; case FAsVal::Str: return A.S.Equals(B.S, ESearchCase::CaseSensitive); default: return A.O == B.O; }
		if (A.T == FAsVal::Obj) return Eq(ToPrim(A), B);       // an object against a value: the object as a value first (ECMA-262 11.9.3)
		if (B.T == FAsVal::Obj) return Eq(A, ToPrim(B));
		return ToNum(A) == ToNum(B);
	}

	FString Path(FSwf::FInst* I)
	{
		FString P; for (FSwf::FInst* C = I; C && C->Parent; C = C->Parent) P = TEXT(".") + C->Name + P;
		return TEXT("_level0") + P;
	}
	TSharedPtr<FSwf::FInst> SharedOf(FSwf::FInst* I)
	{
		if (!I) return nullptr;
		if (!I->Parent) return I == Root.Get() ? Root : nullptr;
		for (const TSharedPtr<FSwf::FInst>& K : I->Parent->Kids) if (K.Get() == I) return K;
		return nullptr;
	}
	bool IsText(const FSwf::FInst* I) const { return Swf->Texts.Contains(I->Char) || I->Char == 65534; }
	TSharedPtr<FAsObj> ClipObj(FSwf::FInst* I)
	{
		if (!I) return nullptr;
		if (!I->Obj)
		{
			I->Obj = MakeShared<FAsObj>(); I->Obj->Clip = SharedOf(I); I->Obj->Proto = IsText(I) ? TextProto : ClipProto;
			if (const FAsVal* C = Classes.Find(I->Char)) { const FAsVal P = Get(*C, TEXT("prototype")); if (P.T == FAsVal::Obj) I->Obj->Proto = P.O; }
		}
		return I->Obj;
	}
	FSwf::FInst* InstOf(const FAsVal& V) { return V.T == FAsVal::Obj ? V.O->Clip.Pin().Get() : nullptr; }   // ponytail: the pin ends here; the tree keeps it alive

	TSharedPtr<FAsObj> NewObj(const TSharedPtr<FAsObj>& Proto = nullptr) { TSharedPtr<FAsObj> O = MakeShared<FAsObj>(); O->Proto = Proto ? Proto : ObjectProto; return O; }
	TSharedPtr<FAsObj> NewArr(const TArray<FAsVal>& Items = {}) { TSharedPtr<FAsObj> O = NewObj(ArrayProto); O->bArray = true; O->Items = Items; return O; }
	FAsVal ArgVal(const FSwfPlayer::FArg& A) { if (A.L.Num()) { TArray<FAsVal> I; for (const FString& S : A.L) I.Add(FAsVal::Of(S)); return FAsVal::Of(NewArr(I)); } return A.bUndef ? FAsVal() : A.bStr ? FAsVal::Of(A.S) : FAsVal::Of(A.N); }   // a game-side value: number, text, a list of texts (a stepper's options) or undefined
	TSharedPtr<FAsObj> NewFunc(FAsNative F = nullptr)
	{
		TSharedPtr<FAsObj> O = NewObj(FuncProto); O->bFunc = true; O->Native = MoveTemp(F);
		TSharedPtr<FAsObj> P = NewObj(); P->Put(TEXT("constructor"), FAsVal::Of(O)); O->Put(TEXT("prototype"), FAsVal::Of(P));
		return O;
	}
	void Fn(const TSharedPtr<FAsObj>& On, const TCHAR* Name, FAsNative F) { On->Put(Name, FAsVal::Of(NewFunc(MoveTemp(F)))); }

	// the movie clip's own properties (spec: "Property" list, _x .. _ymouse), in pixels / percent / degrees
	FBox2f Bounds(const FSwf::FInst& I)
	{
		FBox2f B(ForceInit);
		if (const FSwf::FShape* S = Swf->Shapes.Find(I.Char)) B += S->Bounds;
		else if (const FSwf::FText* T = Swf->Texts.Find(I.Char)) B += T->Bounds;
		for (const TSharedPtr<FSwf::FInst>& K : I.Kids)
		{
			const FBox2f Kb = Bounds(*K); if (!Kb.bIsValid) continue;
			const FVector2f C[4] = {{Kb.Min.X, Kb.Min.Y}, {Kb.Max.X, Kb.Min.Y}, {Kb.Min.X, Kb.Max.Y}, {Kb.Max.X, Kb.Max.Y}};
			for (const FVector2f& P : C) B += K->M.Apply(P);
		}
		return B;
	}
	bool ClipGet(FSwf::FInst* I, const FString& N, FAsVal& Out)
	{
		const FSwf::FMat& M = I->M;
		const float Sx = FMath::Sqrt(M.A * M.A + M.B * M.B), Sy = FMath::Sqrt(M.C * M.C + M.D * M.D);
		if (N == TEXT("_x")) Out = FAsVal::Of(M.Tx / 20.0);
		else if (N == TEXT("_y")) Out = FAsVal::Of(M.Ty / 20.0);
		else if (N == TEXT("_xscale")) Out = FAsVal::Of(Sx * 100.0);
		else if (N == TEXT("_yscale")) Out = FAsVal::Of(Sy * 100.0);
		else if (N == TEXT("_rotation")) Out = FAsVal::Of(FMath::RadiansToDegrees(FMath::Atan2(M.B, M.A)));
		else if (N == TEXT("_alpha")) Out = FAsVal::Of(I->Cx.Mul[3] * 100.0);
		else if (N == TEXT("_visible")) Out = FAsVal::Bo(I->bVisible);
		else if (N == TEXT("_currentframe")) Out = FAsVal::Of(FMath::Max(0, I->Frame) + 1.0);
		else if (N == TEXT("_totalframes") || N == TEXT("_framesloaded")) Out = FAsVal::Of(double(Swf->Frames(*I)));
		else if (N == TEXT("_name")) Out = FAsVal::Of(I->Name);
		else if (N == TEXT("_parent")) Out = I->Parent ? FAsVal::Of(ClipObj(I->Parent)) : FAsVal();
		else if (N == TEXT("_target")) Out = FAsVal::Of(Path(I));
		else if (N == TEXT("_width") || N == TEXT("_height"))
		{
			const FBox2f B = Bounds(*I); FVector2f Sz(0, 0);
			if (B.bIsValid) { FBox2f W(ForceInit); const FVector2f C[4] = {{B.Min.X, B.Min.Y}, {B.Max.X, B.Min.Y}, {B.Min.X, B.Max.Y}, {B.Max.X, B.Max.Y}}; for (const FVector2f& P : C) W += FVector2f(M.A * P.X + M.C * P.Y, M.B * P.X + M.D * P.Y); Sz = W.GetSize(); }
			Out = FAsVal::Of((N == TEXT("_width") ? Sz.X : Sz.Y) / 20.0);
		}
		else if (N == TEXT("_xmouse") || N == TEXT("_ymouse")) { FSwf::FMat W = I->M; for (const FSwf::FInst* P = I->Parent; P; P = P->Parent) W = FSwf::Mul(P->M, W); const float Dt = W.A * W.D - W.B * W.C; const FVector2f Q = MouseAt - FVector2f(W.Tx, W.Ty); Out = FAsVal::Of(FMath::Abs(Dt) < 1e-9f ? 0.0 : (N == TEXT("_xmouse") ? (W.D * Q.X - W.C * Q.Y) : (-W.B * Q.X + W.A * Q.Y)) / Dt / 20.0); }   // the pointer in this clip's own space, px
		else if (IsText(I) && (N == TEXT("text") || N == TEXT("htmlText"))) Out = FAsVal::Of(I->Text);
		else if (IsText(I) && (N == TEXT("textWidth") || N == TEXT("textHeight"))) { Miss(TEXT("text field ") + N); Out = FAsVal::Of(0.0); }
		else if (IsText(I) && (N == TEXT("scroll") || N == TEXT("maxscroll"))) Out = FAsVal::Of(1.0);   // ponytail: every line is drawn (no wrap, no clip: DrawText), so nothing scrolls; CLIK ScrollBar / TextArea see a field that fits (OpenSky as2-display-runtime.md)
		else if (IsText(I) && N == TEXT("bottomScroll"))                               // the last line shown = the line count (line breaks, <br>, </p> between paragraphs)
		{
			const FString& Tx = I->Text; int32 L = 1;
			for (int32 i = 0; i < Tx.Len(); ++i) L += Tx[i] == '\n' || (Tx[i] == '\r' && (i + 1 >= Tx.Len() || Tx[i + 1] != '\n')) || (Tx[i] == '<' && (Tx.Mid(i, 3).Equals(TEXT("<br"), ESearchCase::IgnoreCase) || (Tx.Mid(i, 4).Equals(TEXT("</p>"), ESearchCase::IgnoreCase) && i + 4 < Tx.Len())));
			Out = FAsVal::Of(double(L));
		}
		else return false;
		return true;
	}
	bool ClipSet(FSwf::FInst* I, const FString& N, const FAsVal& V)
	{
		FSwf::FMat& M = I->M;
		const float Sx = FMath::Sqrt(M.A * M.A + M.B * M.B), Sy = FMath::Sqrt(M.C * M.C + M.D * M.D), R = FMath::Atan2(M.B, M.A);
		auto Re = [&](float X, float Y, float Rot) { M.A = X * FMath::Cos(Rot); M.B = X * FMath::Sin(Rot); M.C = -Y * FMath::Sin(Rot); M.D = Y * FMath::Cos(Rot); };   // ponytail: skew dropped
		const double D = ToNum(V); const bool bNum = FMath::IsFinite(D);
		if (N == TEXT("_x")) { if (bNum) M.Tx = D * 20; }
		else if (N == TEXT("_y")) { if (bNum) M.Ty = D * 20; }
		else if (N == TEXT("_xscale")) { if (bNum) Re(D / 100, Sy, R); }
		else if (N == TEXT("_yscale")) { if (bNum) Re(Sx, D / 100, R); }
		else if (N == TEXT("_rotation")) { if (bNum) Re(Sx, Sy, FMath::DegreesToRadians(D)); }
		else if (N == TEXT("_alpha")) { if (bNum) I->Cx.Mul[3] = (D == 30 && Owner && Owner->DimAlpha >= 0 ? Owner->DimAlpha : D) / 100; }   // ponytail: 30 = the menus' "row not picked" fade (settings, controls lists), lifted to DimAlpha by that number alone; a tween passing exactly 30 would jump once
		else if (N == TEXT("_visible")) I->bVisible = ToBool(V);
		else if (N == TEXT("_width") || N == TEXT("_height"))
		{
			const FBox2f B = Bounds(*I); if (!B.bIsValid || !bNum) return true;
			const float Base = (N == TEXT("_width") ? B.GetSize().X : B.GetSize().Y) / 20;
			if (Base > 0) { if (N == TEXT("_width")) Re(D / Base, Sy, R); else Re(Sx, D / Base, R); }
		}
		else if (N == TEXT("_name")) I->Name = ToStr(V);
		else if (IsText(I) && (N == TEXT("text") || N == TEXT("htmlText"))) { I->Text = Tr(ToStr(V)); Dirty(); return true; }
		else return false;
		I->bMoved = true; Dirty();
		return true;
	}

	FAsVal Get(const FAsVal& On, const FString& N)
	{
		TSharedPtr<FAsObj> O;
		switch (On.T)
		{
		case FAsVal::Str: if (N == TEXT("length")) return FAsVal::Of(double(On.S.Len())); O = StringProto; break;
		case FAsVal::Num: O = NumberProto; break;
		case FAsVal::Bool: O = BoolProto; break;
		case FAsVal::Obj: O = On.O; break;
		default: return FAsVal();
		}
		if (O == On.O)
		{
			if (FSwf::FInst* I = InstOf(On))
			{
				FAsVal V; if (ClipGet(I, N, V)) return V;
				if (const FAsVal* P = O->Props.Find(N)) return *P;
				for (const TSharedPtr<FSwf::FInst>& K : I->Kids) if (K->Name == N && !N.IsEmpty()) return FAsVal::Of(ClipObj(K.Get()));
			}
			if (O->bArray)
			{
				if (N == TEXT("length")) return FAsVal::Of(double(O->Items.Num()));
				if (N.IsNumeric()) { const int32 i = FCString::Atoi(*N); return O->Items.IsValidIndex(i) ? O->Items[i] : FAsVal(); }
			}
			if (N == TEXT("__proto__")) return FAsVal::Of(O->Proto);
			if (O->bSuper) O = O->Proto;
		}
		const TSharedPtr<FAsObj> From = O;
		for (int32 d = 0; O && d < 64; O = O->Proto, ++d)
		{
			if (const FAsVal* P = O->Props.Find(N)) return *P;
			if (const TPair<FAsVal, FAsVal>* G = O->GetSet.Find(N)) return CallF(G->Key, On, {});
		}
		if (!N.StartsWith(TEXT("__")))                                                     // the compiler's class-property getter, after the lookup misses (OpenSky as2-runtime.md "Objects")
		{
			TSharedPtr<FAsObj> P = From;
			for (int32 d = 0; P && P != ObjectProto && d < 64; P = P->Proto, ++d)
				if (const FAsVal* G = P->Props.Find(TEXT("__get__") + N)) { const FAsVal Gv = *G; if (Gv.T == FAsVal::Obj && Gv.O->bFunc) return CallF(Gv, On, {}); break; }
		}
		return FAsVal();
	}
	void Set(const FAsVal& On, const FString& N, const FAsVal& V)
	{
		if (On.T != FAsVal::Obj) return;
		FAsObj& O = *On.O;
		if (FSwf::FInst* I = InstOf(On)) if (ClipSet(I, N, V)) return;
		if (O.bArray)
		{
			if (N == TEXT("length")) { O.Items.SetNum(FMath::Max(0, ToInt(V))); return; }
			if (N.IsNumeric()) { const int32 i = FCString::Atoi(*N); if (i >= 0 && i < 1000000) { if (i >= O.Items.Num()) O.Items.SetNum(i + 1); O.Items[i] = V; } return; }
		}
		if (N == TEXT("__proto__")) { O.Proto = V.T == FAsVal::Obj ? V.O : nullptr; return; }
		for (TSharedPtr<FAsObj> P = On.O; P; P = P->Proto)
			if (const TPair<FAsVal, FAsVal>* G = P->GetSet.Find(N)) { if (G->Value.T == FAsVal::Obj) CallF(G->Value, On, {V}); return; }
		if (!O.Props.Contains(N) && !N.StartsWith(TEXT("__")))                            // the compiler's class-property setter, when no plain slot holds the name (OpenSky as2-runtime.md "Objects")
		{
			TSharedPtr<FAsObj> P = On.O;
			for (int32 d = 0; P && P != ObjectProto && d < 64; P = P->Proto, ++d)
				if (const FAsVal* S = P->Props.Find(TEXT("__set__") + N)) { const FAsVal Sv = *S; if (Sv.T == FAsVal::Obj && Sv.O->bFunc) { CallF(Sv, On, {V}); return; } break; }
		}
		if (V.T == FAsVal::Obj && V.O->bFunc && !V.O->Home.IsValid()) V.O->Home = On.O;
		O.Put(N, V);
	}
	bool Has(const TSharedPtr<FAsObj>& O, const FString& N)
	{
		if (FSwf::FInst* I = O->Clip.Pin().Get())
		{
			if (N.StartsWith(TEXT("_"))) { FAsVal V; if (ClipGet(I, N, V)) return true; }
			for (const TSharedPtr<FSwf::FInst>& K : I->Kids) if (K->Name == N) return true;
		}
		for (TSharedPtr<FAsObj> P = O; P && P != ObjectProto; P = P->Proto) if (P->Props.Contains(N) || P->GetSet.Contains(N)) return true;
		return false;
	}

	FAsVal GetVar(FCtx& X, const FString& Name)
	{
		int32 Dot;
		if (Name.FindChar(TEXT('.'), Dot) && Dot > 0)
		{
			FAsVal V = GetVar(X, Name.Left(Dot)); TArray<FString> Parts; Name.Mid(Dot + 1).ParseIntoArray(Parts, TEXT("."));
			for (const FString& P : Parts) V = Get(V, P);
			return V;
		}
		if (Name == TEXT("this")) return X.This;
		if (Name == TEXT("_global")) return FAsVal::Of(Global);
		if (Name == TEXT("_root") || Name == TEXT("_level0")) return FAsVal::Of(ClipObj(Root.Get()));
		if (Name == TEXT("_parent")) return X.Target && X.Target->Parent ? FAsVal::Of(ClipObj(X.Target->Parent)) : FAsVal();
		for (int32 i = X.Scope.Num() - 1; i >= 0; --i) if (X.Scope[i] && Has(X.Scope[i], Name)) return Get(FAsVal::Of(X.Scope[i]), Name);
		if (X.Target) { const TSharedPtr<FAsObj> T = ClipObj(X.Target); if (Has(T, Name)) return Get(FAsVal::Of(T), Name); }
		if (const FAsVal* G = Global->Props.Find(Name)) return *G;
		return FAsVal();
	}
	void SetVar(FCtx& X, const FString& Name, const FAsVal& V)
	{
		int32 Dot;
		if (Name.FindChar(TEXT('.'), Dot) && Name.FindLastChar(TEXT('.'), Dot) && Dot > 0) { Set(GetVar(X, Name.Left(Dot)), Name.Mid(Dot + 1), V); return; }
		for (int32 i = X.Scope.Num() - 1; i >= 0; --i) if (X.Scope[i] && X.Scope[i]->Props.Contains(Name)) { Set(FAsVal::Of(X.Scope[i]), Name, V); return; }
		if (X.Target) Set(FAsVal::Of(ClipObj(X.Target)), Name, V);
		else if (X.Act) X.Act->Put(Name, V);
	}

	FAsVal CallF(const FAsVal& F, const FAsVal& This, const TArray<FAsVal>& Args)
	{
		if (F.T != FAsVal::Obj || !F.O->bFunc) return FAsVal();
		FAsObj& Fo = *F.O;
		if (Fo.Native) return Fo.Native(*this, This, Args);
		if (Deep > 256)                                                       // Flash's 256-call default (OpenSky as2-runtime.md "Bounds"); a loop: named by the property it was stored under (check)
		{
			FString Nm = TEXT("?");
			if (TSharedPtr<FAsObj> H = Fo.Home.Pin())
			{
				for (const TPair<FString, FAsVal>& P : H->Props) if (P.Value.T == FAsVal::Obj && P.Value.O == F.O) Nm = P.Key;
				for (const TPair<FString, TPair<FAsVal, FAsVal>>& P : H->GetSet) if (P.Value.Key.O == F.O || P.Value.Value.O == F.O) Nm = P.Key + (P.Value.Key.O == F.O ? TEXT(" (getter)") : TEXT(" (setter)"));
			}
			Miss(TEXT("calls nested over 256: ") + Nm); return FAsVal();
		}
		FCtx X; X.Pool = Fo.Pool; X.Target = Fo.Target; X.This = This; X.Func = F.O; X.Scope = Fo.Scope;
		X.Act = NewObj(); X.Scope.Add(X.Act);
		TSharedPtr<FAsObj> Argv = NewArr(Args); Argv->Put(TEXT("callee"), F);
		TSharedPtr<FAsObj> Super = NewObj(); Super->bSuper = true;   // super: the class above the one this function belongs to
		{
			const FAsVal Pr = Get(F, TEXT("prototype")); const FAsVal Up = Pr.T == FAsVal::Obj ? Get(Pr, TEXT("__constructor__")) : FAsVal();
			if (Up.T == FAsVal::Obj) { Super->Proto = Pr.O->Proto; Super->SuperCtor = Up; }   // a constructor of a class that extends another
			else if (TSharedPtr<FAsObj> H = Fo.Home.Pin()) { Super->Proto = H->Proto; Super->SuperCtor = H->Proto ? Get(FAsVal::Of(H), TEXT("__constructor__")) : FAsVal(); }
			else if (This.T == FAsVal::Obj && This.O->Proto) Super->Proto = This.O->Proto->Proto;
		}
		TArray<FAsVal> Regs;
		if (Fo.bF2)
		{
			Regs.SetNum(FMath::Max<int32>(Fo.NRegs, 8));
			int32 R = 1;
			if (Fo.Flags & 0x01) Regs[R++] = This;
			if (Fo.Flags & 0x04) Regs[R++] = FAsVal::Of(Argv);
			if (Fo.Flags & 0x10) Regs[R++] = FAsVal::Of(Super);
			if (Fo.Flags & 0x40) Regs[R++] = FAsVal::Of(ClipObj(Root.Get()));
			if (Fo.Flags & 0x80) Regs[R++] = X.Target && X.Target->Parent ? FAsVal::Of(ClipObj(X.Target->Parent)) : FAsVal();
			if (Fo.Flags & 0x100) Regs[R++] = FAsVal::Of(Global);
			if (!(Fo.Flags & 0x08)) X.Act->Put(TEXT("arguments"), FAsVal::Of(Argv));
			if (!(Fo.Flags & 0x20)) X.Act->Put(TEXT("super"), FAsVal::Of(Super));
			for (int32 i = 0; i < Fo.Params.Num(); ++i)
			{
				const FAsVal A = Args.IsValidIndex(i) ? Args[i] : FAsVal();
				if (Fo.Params[i].Key && Fo.Params[i].Key < Regs.Num()) Regs[Fo.Params[i].Key] = A; else X.Act->Put(Fo.Params[i].Value, A);
			}
		}
		else
		{
			Regs.SetNum(4);
			X.Act->Put(TEXT("arguments"), FAsVal::Of(Argv)); X.Act->Put(TEXT("super"), FAsVal::Of(Super));
			for (int32 i = 0; i < Fo.Params.Num(); ++i) X.Act->Put(Fo.Params[i].Value, Args.IsValidIndex(i) ? Args[i] : FAsVal());
		}
		X.Regs = &Regs;
		++Deep; const FAsVal R = Run(Fo.Code, Fo.Len, X); --Deep;
		return R;
	}
	FAsVal Construct(const FAsVal& Ctor, const TArray<FAsVal>& Args)
	{
		if (Ctor.T != FAsVal::Obj || !Ctor.O->bFunc) return FAsVal();
		const FAsVal P = Get(Ctor, TEXT("prototype"));
		TSharedPtr<FAsObj> O = NewObj(P.T == FAsVal::Obj ? P.O : ObjectProto);
		O->Put(TEXT("__constructor__"), Ctor);
		const FAsVal R = CallF(Ctor, FAsVal::Of(O), Args);
		O->Props.Remove(TEXT("__constructor__")); O->Order.Remove(TEXT("__constructor__"));
		return R.T == FAsVal::Obj && !Ctor.O->Native ? R : (R.T == FAsVal::Obj && Ctor.O->Native ? R : FAsVal::Of(O));
	}

	// timelines
	int32 FrameOf(FSwf::FInst* I, const FAsVal& V)
	{
		if (V.T == FAsVal::Str && !V.S.IsNumeric()) { const int32 L = Swf->Label(*I, V.S); if (L < 0) Miss(FString::Printf(TEXT("frame label %s (on %s, char %d, %d labels)"), *V.S, *I->Name, I->Char, Swf->Sprites.Contains(I->Char) ? Swf->Sprites[I->Char].Labels.Num() : -1)); return L; }
		return ToInt(V) - 1;
	}
	void Settle(const TArray<FSwf::FInst*>& BornRaw, const TArray<TPair<FSwf::FInst*, int32>>& EnteredRaw)
	{
		TArray<TSharedPtr<FSwf::FInst>> Born; for (FSwf::FInst* B : BornRaw) if (TSharedPtr<FSwf::FInst> S = SharedOf(B)) Born.Add(S);
		TArray<TPair<TWeakPtr<FSwf::FInst>, int32>> Entered; for (const auto& E : EnteredRaw) Entered.Add({SharedOf(E.Key), E.Value});
		for (const TSharedPtr<FSwf::FInst>& B : Born) if (const FSwf::FText* T = Swf->Texts.Find(B->Char)) B->Text = Tr(T->Initial);
		for (int32 i = Born.Num() - 1; i >= 0; --i) Build(Born[i].Get());   // kids before their parents (ponytail: the player's own order unchecked)
		for (int32 i = Born.Num() - 1; i >= 0; --i) if (Born[i]->Obj) { const FAsVal L = Get(FAsVal::Of(Born[i]->Obj), TEXT("onLoad")); if (L.T == FAsVal::Obj && L.O->bFunc) CallF(L, FAsVal::Of(Born[i]->Obj), {}); }   // every constructor of the frame before any onLoad (OpenSky as2-display-runtime.md: the race menu's Done button)
		for (const auto& E : Entered) if (Running) Queued.Add(E); else if (TSharedPtr<FSwf::FInst> I = E.Key.Pin()) RunFrame(I.Get(), E.Value);   // a goto from code: its frame code waits till the running code ends (Flash's action queue; unchecked here)
	}
	void Build(FSwf::FInst* I)
	{
		const FAsVal* C = Classes.Find(I->Char);
		const TSharedPtr<FAsObj> O = ClipObj(I);
		if (I->Init.Num()) { FCtx X; X.Target = I; X.This = FAsVal::Of(O); X.Scope.Add(O); X.Regs = &Regs4; Run(I->Init.GetData(), I->Init.Num(), X); }   // component settings, then the class (Flash's order: unchecked)
		if (C) { CallF(*C, FAsVal::Of(O), {}); if (Owner) Owner->NotRun.FindOrAdd(TEXT("(info) class objects built"))++; }
	}
	void RunFrame(FSwf::FInst* I, int32 Frame)
	{
		const FSwf::FSprite* Sp = I->Char ? Swf->Sprites.Find(I->Char) : &Swf->Root;
		if (!Sp) return;
		for (const TPair<int32, TArray<uint8>>& A : Sp->Actions)
			if (A.Key == Frame) { FCtx X; X.Target = I; X.This = FAsVal::Of(ClipObj(I)); X.Scope.Add(ClipObj(I)); X.Regs = &Regs4; Run(A.Value.GetData(), A.Value.Num(), X); }
	}
	void GoTo(FSwf::FInst* I, int32 Frame, bool bPlay)
	{
		if (!I || Frame < 0) return;
		I->bPlaying = bPlay;
		TArray<FSwf::FInst*> Born; TArray<TPair<FSwf::FInst*, int32>> Entered;
		Swf->GoTo(*I, Frame, &Born, &Entered);
		if (Entered.Num()) Dirty();
		Settle(Born, Entered);
	}
	FSwf::FInst* AddKid(FSwf::FInst* P, uint16 Char, const FString& Name, int32 Depth)
	{
		Depth = FMath::Min(Depth, 49151);                                                // 16-bit depths: the top slot (OpenSky as2-display-runtime.md)
		if (++NodesMade > 4096) Miss(TEXT("over 4,096 clips made by code (check: a runaway attachMovie loop)"));   // ponytail: counted, still made (callers expect a clip); counts script-made clips only
		P->Kids.RemoveAll([Depth](const TSharedPtr<FSwf::FInst>& K) { return K->Depth == Depth; });
		TSharedPtr<FSwf::FInst> N = MakeShared<FSwf::FInst>(); N->Char = Char; N->Name = Name; N->Depth = Depth; N->Parent = P; N->bScriptMade = true;
		Dirty(); P->Kids.Add(N); P->Kids.Sort([](const TSharedPtr<FSwf::FInst>& A, const TSharedPtr<FSwf::FInst>& B) { return A->Depth < B->Depth; });
		return N.Get();
	}

	void Setup();
	FAsVal Run(const uint8* C, int32 Len, FCtx& X);
	FAsVal RunCode(const uint8* C, int32 Len, FCtx& X);
	int32 Running = 0; TArray<TPair<TWeakPtr<FSwf::FInst>, int32>> Queued;   // code running now (depth); frame code waiting for it to end
	int64 Steps = 0;                                     // actions run since the outermost Run began (the shared budget)
	FRandomStream Rng{0x5EED};                           // Math.random / random(n): the movie's own seeded stream, so a menu draws the same twice (OpenSky as2-display-runtime.md; our seed)
	TArray<FAsVal> SelListeners;                         // Selection.addListener objects (CLIK FocusHandler): hear onSetFocus(old, new, controller)
	void RouteKey(int32 Code);                           // a key down to the menu's handleInput / CLIK FocusHandler (FSwfPlayer::bRouteKeys)
};

void FAsVm::Setup()
{
	ObjectProto = MakeShared<FAsObj>();
	FuncProto = MakeShared<FAsObj>(); FuncProto->Proto = ObjectProto;
	Global = NewObj();
	auto Class = [&](const TCHAR* Name, FAsNative F, TSharedPtr<FAsObj> Proto) { TSharedPtr<FAsObj> C = NewFunc(MoveTemp(F)); if (Proto) { C->Put(TEXT("prototype"), FAsVal::Of(Proto)); Proto->Put(TEXT("constructor"), FAsVal::Of(C)); } Global->Put(Name, FAsVal::Of(C)); return C; };
	ArrayProto = NewObj(); StringProto = NewObj(); NumberProto = NewObj(); BoolProto = NewObj(); ClipProto = NewObj(); TextProto = NewObj();
	auto Arg = [](const TArray<FAsVal>& A, int32 i) { return A.IsValidIndex(i) ? A[i] : FAsVal(); };

	TSharedPtr<FAsObj> Obj = Class(TEXT("Object"), [](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { return A.Num() && A[0].T == FAsVal::Obj ? A[0] : (This.T == FAsVal::Obj ? This : FAsVal::Of(V.NewObj())); }, ObjectProto);
	Fn(Obj, TEXT("registerClass"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A)
	{
		const uint16* Id = A.Num() ? V.Swf->Exports.Find(V.ToStr(A[0])) : nullptr;
		if (!Id) { V.Miss(TEXT("registerClass of a symbol not exported here")); return FAsVal::Bo(false); }
		V.Classes.Add(*Id, A.IsValidIndex(1) ? A[1] : FAsVal()); return FAsVal::Bo(true);
	});
	Fn(ObjectProto, TEXT("hasOwnProperty"), [](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { return FAsVal::Bo(This.T == FAsVal::Obj && A.Num() && This.O->Props.Contains(V.ToStr(A[0]))); });
	Fn(ObjectProto, TEXT("addProperty"), [](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { if (This.T == FAsVal::Obj && A.Num() >= 2) This.O->GetSet.Add(V.ToStr(A[0]), {A[1], A.IsValidIndex(2) ? A[2] : FAsVal()}); return FAsVal::Bo(true); });
	Fn(ObjectProto, TEXT("toString"), [](FAsVm&, const FAsVal&, const TArray<FAsVal>&) { return FAsVal::Of(FString(TEXT("[object Object]"))); });
	Fn(ObjectProto, TEXT("valueOf"), [](FAsVm&, const FAsVal& This, const TArray<FAsVal>&) { return This; });
	Fn(ObjectProto, TEXT("watch"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>&) { V.Miss(TEXT("Object.watch")); return FAsVal::Bo(false); });
	TSharedPtr<FAsObj> FnC = Class(TEXT("Function"), nullptr, FuncProto);
	Fn(FuncProto, TEXT("call"), [Arg](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { TArray<FAsVal> R = A; if (R.Num()) R.RemoveAt(0); return V.CallF(This, Arg(A, 0), R); });
	Fn(FuncProto, TEXT("apply"), [Arg](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { const FAsVal L = Arg(A, 1); return V.CallF(This, Arg(A, 0), L.T == FAsVal::Obj && L.O->bArray ? L.O->Items : TArray<FAsVal>()); });

	Class(TEXT("Array"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A)
	{
		if (A.Num() == 1 && A[0].T == FAsVal::Num) { TArray<FAsVal> I; I.SetNum(FMath::Clamp(int32(A[0].N), 0, 1000000)); return FAsVal::Of(V.NewArr(I)); }
		return FAsVal::Of(V.NewArr(A));
	}, ArrayProto);
	auto Items = [](const FAsVal& This) -> TArray<FAsVal>* { return This.T == FAsVal::Obj && This.O->bArray ? &This.O->Items : nullptr; };
	Fn(ArrayProto, TEXT("push"), [Items](FAsVm&, const FAsVal& This, const TArray<FAsVal>& A) { TArray<FAsVal>* I = Items(This); if (!I) return FAsVal(); I->Append(A); return FAsVal::Of(double(I->Num())); });
	Fn(ArrayProto, TEXT("pop"), [Items](FAsVm&, const FAsVal& This, const TArray<FAsVal>&) { TArray<FAsVal>* I = Items(This); return I && I->Num() ? I->Pop() : FAsVal(); });
	Fn(ArrayProto, TEXT("shift"), [Items](FAsVm&, const FAsVal& This, const TArray<FAsVal>&) { TArray<FAsVal>* I = Items(This); if (!I || !I->Num()) return FAsVal(); const FAsVal F = (*I)[0]; I->RemoveAt(0); return F; });
	Fn(ArrayProto, TEXT("unshift"), [Items](FAsVm&, const FAsVal& This, const TArray<FAsVal>& A) { TArray<FAsVal>* I = Items(This); if (!I) return FAsVal(); I->Insert(A, 0); return FAsVal::Of(double(I->Num())); });
	Fn(ArrayProto, TEXT("join"), [Items, Arg](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { TArray<FAsVal>* I = Items(This); if (!I) return FAsVal(); TArray<FString> P; for (const FAsVal& X : *I) P.Add(X.T == FAsVal::Undef ? FString() : V.ToStr(X)); return FAsVal::Of(FString::Join(P, A.Num() ? *V.ToStr(A[0]) : TEXT(","))); });
	Fn(ArrayProto, TEXT("toString"), [Items](FAsVm& V, const FAsVal& This, const TArray<FAsVal>&) { return FAsVal::Of(V.ToStr(This)); });
	Fn(ArrayProto, TEXT("reverse"), [Items](FAsVm&, const FAsVal& This, const TArray<FAsVal>&) { if (TArray<FAsVal>* I = Items(This)) Algo::Reverse(*I); return This; });
	Fn(ArrayProto, TEXT("concat"), [Items](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { TArray<FAsVal> R; if (TArray<FAsVal>* I = Items(This)) R = *I; for (const FAsVal& X : A) { if (TArray<FAsVal>* J = Items(X)) R.Append(*J); else R.Add(X); } return FAsVal::Of(V.NewArr(R)); });
	Fn(ArrayProto, TEXT("slice"), [Items](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A)
	{
		TArray<FAsVal>* I = Items(This); if (!I) return FAsVal(); const int32 N = I->Num();
		int32 S = A.Num() ? V.ToInt(A[0]) : 0, E = A.Num() > 1 ? V.ToInt(A[1]) : N; if (S < 0) S += N; if (E < 0) E += N; S = FMath::Clamp(S, 0, N); E = FMath::Clamp(E, S, N);
		return FAsVal::Of(V.NewArr(TArray<FAsVal>(I->GetData() + S, E - S)));
	});
	Fn(ArrayProto, TEXT("splice"), [Items](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A)
	{
		TArray<FAsVal>* I = Items(This); if (!I || !A.Num()) return FAsVal(); const int32 N = I->Num();
		int32 S = V.ToInt(A[0]); if (S < 0) S += N; S = FMath::Clamp(S, 0, N); const int32 Cnt = FMath::Clamp(A.Num() > 1 ? V.ToInt(A[1]) : N - S, 0, N - S);
		TArray<FAsVal> Out(I->GetData() + S, Cnt); I->RemoveAt(S, Cnt);
		for (int32 k = 2; k < A.Num(); ++k) I->Insert(A[k], S + k - 2);
		return FAsVal::Of(V.NewArr(Out));
	});
	Fn(ArrayProto, TEXT("sort"), [Items](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A)
	{
		TArray<FAsVal>* I = Items(This); if (!I) return This;
		if (A.Num() && A[0].T == FAsVal::Obj && A[0].O->bFunc) { const FAsVal F = A[0]; I->StableSort([&](const FAsVal& X, const FAsVal& Y) { return V.ToNum(V.CallF(F, FAsVal(), {X, Y})) < 0; }); }
		else { if (A.Num()) V.Miss(TEXT("Array.sort options")); I->StableSort([&](const FAsVal& X, const FAsVal& Y) { return V.ToStr(X).Compare(V.ToStr(Y), ESearchCase::CaseSensitive) < 0; }); }
		return This;
	});
	Fn(ArrayProto, TEXT("sortOn"), [](FAsVm& V, const FAsVal& This, const TArray<FAsVal>&) { V.Miss(TEXT("Array.sortOn")); return This; });

	TSharedPtr<FAsObj> Str = Class(TEXT("String"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { return FAsVal::Of(A.Num() ? V.ToStr(A[0]) : FString()); }, StringProto);
	auto S_ = [](FAsVm& V, const FAsVal& This) { return V.ToStr(This); };
	Fn(Str, TEXT("fromCharCode"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { FString S; for (const FAsVal& C : A) S.AppendChar(TCHAR(V.ToInt(C))); return FAsVal::Of(S); });
	Fn(StringProto, TEXT("toString"), [S_](FAsVm& V, const FAsVal& This, const TArray<FAsVal>&) { return FAsVal::Of(S_(V, This)); });
	Fn(StringProto, TEXT("toUpperCase"), [S_](FAsVm& V, const FAsVal& This, const TArray<FAsVal>&) { return FAsVal::Of(S_(V, This).ToUpper()); });
	Fn(StringProto, TEXT("toLowerCase"), [S_](FAsVm& V, const FAsVal& This, const TArray<FAsVal>&) { return FAsVal::Of(S_(V, This).ToLower()); });
	Fn(StringProto, TEXT("charAt"), [S_](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { const FString S = S_(V, This); const int32 i = A.Num() ? V.ToInt(A[0]) : 0; return FAsVal::Of(S.IsValidIndex(i) ? S.Mid(i, 1) : FString()); });
	Fn(StringProto, TEXT("charCodeAt"), [S_](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { const FString S = S_(V, This); const int32 i = A.Num() ? V.ToInt(A[0]) : 0; return FAsVal::Of(S.IsValidIndex(i) ? double(S[i]) : NAN); });
	Fn(StringProto, TEXT("indexOf"), [S_](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { return FAsVal::Of(double(S_(V, This).Find(A.Num() ? V.ToStr(A[0]) : FString(), ESearchCase::CaseSensitive, ESearchDir::FromStart, A.Num() > 1 ? V.ToInt(A[1]) : 0))); });
	Fn(StringProto, TEXT("lastIndexOf"), [S_](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { return FAsVal::Of(double(S_(V, This).Find(A.Num() ? V.ToStr(A[0]) : FString(), ESearchCase::CaseSensitive, ESearchDir::FromEnd))); });
	Fn(StringProto, TEXT("substr"), [S_](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { const FString S = S_(V, This); int32 St = A.Num() ? V.ToInt(A[0]) : 0; if (St < 0) St = FMath::Max(0, S.Len() + St); return FAsVal::Of(S.Mid(St, A.Num() > 1 ? V.ToInt(A[1]) : MAX_int32)); });
	Fn(StringProto, TEXT("substring"), [S_](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { const FString S = S_(V, This); int32 St = FMath::Clamp(A.Num() ? V.ToInt(A[0]) : 0, 0, S.Len()), En = FMath::Clamp(A.Num() > 1 ? V.ToInt(A[1]) : S.Len(), 0, S.Len()); if (St > En) Swap(St, En); return FAsVal::Of(S.Mid(St, En - St)); });
	Fn(StringProto, TEXT("slice"), [S_](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { const FString S = S_(V, This); const int32 N = S.Len(); int32 St = A.Num() ? V.ToInt(A[0]) : 0, En = A.Num() > 1 ? V.ToInt(A[1]) : N; if (St < 0) St += N; if (En < 0) En += N; St = FMath::Clamp(St, 0, N); En = FMath::Clamp(En, St, N); return FAsVal::Of(S.Mid(St, En - St)); });
	Fn(StringProto, TEXT("split"), [S_](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A)
	{
		const FString S = S_(V, This); TArray<FAsVal> Out;
		if (!A.Num() || A[0].T == FAsVal::Undef) Out.Add(FAsVal::Of(S));
		else { const FString D = V.ToStr(A[0]); if (D.IsEmpty()) for (TCHAR C : S) Out.Add(FAsVal::Of(FString(1, &C))); else { TArray<FString> P; S.ParseIntoArray(P, *D, false); for (const FString& X : P) Out.Add(FAsVal::Of(X)); } }
		return FAsVal::Of(V.NewArr(Out));
	});
	Fn(StringProto, TEXT("concat"), [S_](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { FString S = S_(V, This); for (const FAsVal& X : A) S += V.ToStr(X); return FAsVal::Of(S); });

	TSharedPtr<FAsObj> Num = Class(TEXT("Number"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { return FAsVal::Of(A.Num() ? V.ToNum(A[0]) : 0.0); }, NumberProto);
	Num->Put(TEXT("MAX_VALUE"), FAsVal::Of(DBL_MAX)); Num->Put(TEXT("MIN_VALUE"), FAsVal::Of(4.9406564584124654e-324)); Num->Put(TEXT("NaN"), FAsVal::Of(NAN));
	Num->Put(TEXT("POSITIVE_INFINITY"), FAsVal::Of(INFINITY)); Num->Put(TEXT("NEGATIVE_INFINITY"), FAsVal::Of(-INFINITY));
	Fn(NumberProto, TEXT("toString"), [](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A)
	{
		const int32 Rx = A.Num() ? V.ToInt(A[0]) : 10; const double N = V.ToNum(This);
		if (Rx == 10 || Rx < 2 || Rx > 36 || !FMath::IsFinite(N)) return FAsVal::Of(NumStr(N));
		int64 I = int64(N); const bool bNeg = I < 0; if (bNeg) I = -I; FString S; do { S.InsertAt(0, TCHAR("0123456789abcdefghijklmnopqrstuvwxyz"[I % Rx])); I /= Rx; } while (I);
		return FAsVal::Of(bNeg ? TEXT("-") + S : S);
	});
	Fn(NumberProto, TEXT("valueOf"), [](FAsVm& V, const FAsVal& This, const TArray<FAsVal>&) { return This.T == FAsVal::Obj ? FAsVal::Of(double(NAN)) : FAsVal::Of(V.ToNum(This)); });   // an object here would ask valueOf again (ToPrim)
	Class(TEXT("Boolean"), [](FAsVm&, const FAsVal&, const TArray<FAsVal>& A) { return FAsVal::Bo(A.Num() && ToBool(A[0])); }, BoolProto);

	TSharedPtr<FAsObj> M = NewObj(); Global->Put(TEXT("Math"), FAsVal::Of(M));
	M->Put(TEXT("PI"), FAsVal::Of(UE_DOUBLE_PI)); M->Put(TEXT("E"), FAsVal::Of(UE_DOUBLE_EULERS_NUMBER)); M->Put(TEXT("SQRT2"), FAsVal::Of(UE_DOUBLE_SQRT_2)); M->Put(TEXT("LN2"), FAsVal::Of(0.6931471805599453)); M->Put(TEXT("LN10"), FAsVal::Of(2.302585092994046));
	auto M1 = [&](const TCHAR* N, double (*F)(double)) { Fn(M, N, [F](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { return FAsVal::Of(F(A.Num() ? V.ToNum(A[0]) : NAN)); }); };
	M1(TEXT("abs"), [](double X) { return FMath::Abs(X); }); M1(TEXT("floor"), [](double X) { return FMath::FloorToDouble(X); }); M1(TEXT("ceil"), [](double X) { return FMath::CeilToDouble(X); });
	M1(TEXT("round"), [](double X) { return FMath::FloorToDouble(X + 0.5); }); M1(TEXT("sqrt"), [](double X) { return FMath::Sqrt(X); }); M1(TEXT("sin"), [](double X) { return FMath::Sin(X); });
	M1(TEXT("cos"), [](double X) { return FMath::Cos(X); }); M1(TEXT("tan"), [](double X) { return FMath::Tan(X); }); M1(TEXT("atan"), [](double X) { return FMath::Atan(X); });
	M1(TEXT("asin"), [](double X) { return FMath::Asin(X); }); M1(TEXT("acos"), [](double X) { return FMath::Acos(X); }); M1(TEXT("exp"), [](double X) { return FMath::Exp(X); }); M1(TEXT("log"), [](double X) { return FMath::Loge(X); });
	Fn(M, TEXT("atan2"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { return FAsVal::Of(A.Num() > 1 ? FMath::Atan2(V.ToNum(A[0]), V.ToNum(A[1])) : NAN); });
	Fn(M, TEXT("pow"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { return FAsVal::Of(A.Num() > 1 ? FMath::Pow(V.ToNum(A[0]), V.ToNum(A[1])) : NAN); });
	Fn(M, TEXT("min"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { double R = INFINITY; for (const FAsVal& X : A) { const double N = V.ToNum(X); if (FMath::IsNaN(N)) return FAsVal::Of(NAN); R = FMath::Min(R, N); } return FAsVal::Of(R); });
	Fn(M, TEXT("max"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { double R = -INFINITY; for (const FAsVal& X : A) { const double N = V.ToNum(X); if (FMath::IsNaN(N)) return FAsVal::Of(NAN); R = FMath::Max(R, N); } return FAsVal::Of(R); });
	Fn(M, TEXT("random"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>&) { return FAsVal::Of(double(V.Rng.FRand())); });
	Fn(Global, TEXT("random"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { return FAsVal::Of(FMath::FloorToDouble(V.Rng.FRand() * (A.Num() ? FMath::Max(0.0, V.ToNum(A[0])) : 0.0))); });   // random(n): 0 .. n-1

	Fn(Global, TEXT("parseInt"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { const FString S = A.Num() ? V.ToStr(A[0]).TrimStartAndEnd() : FString(); TCHAR* End = nullptr; const int32 Rx = A.Num() > 1 ? V.ToInt(A[1]) : (S.StartsWith(TEXT("0x")) ? 16 : 10); const int64 R = FCString::Strtoi64(*S, &End, Rx); return FAsVal::Of(End == *S ? NAN : double(R)); });
	Fn(Global, TEXT("parseFloat"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { const FString S = A.Num() ? V.ToStr(A[0]).TrimStartAndEnd() : FString(); return FAsVal::Of(S.IsEmpty() || !(FChar::IsDigit(S[0]) || S[0] == '-' || S[0] == '.' || S[0] == '+') ? NAN : FCString::Atod(*S)); });
	Fn(Global, TEXT("isNaN"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { return FAsVal::Bo(!A.Num() || FMath::IsNaN(V.ToNum(A[0]))); });
	Fn(Global, TEXT("isFinite"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { return FAsVal::Bo(A.Num() && FMath::IsFinite(V.ToNum(A[0]))); });
	Fn(Global, TEXT("int"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { return FAsVal::Of(double(A.Num() ? V.ToInt(A[0]) : 0)); });
	Fn(Global, TEXT("getTimer"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>&) { return FAsVal::Of(FMath::FloorToDouble(V.Clock * 1000)); });
	Fn(Global, TEXT("ASSetPropFlags"), [](FAsVm&, const FAsVal&, const TArray<FAsVal>&) { return FAsVal(); });   // hides names from for..in: not needed to draw
	auto Interval = [](bool bOnce) { return [bOnce](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A)
	{
		if (V.Timers.Num() >= 256) { V.Miss(TEXT("timer over 256 (not set)")); return FAsVal(); }   // OpenSky as2-input.md
		FTimer T; T.Id = V.NextTimer++; T.bOnce = bOnce; int32 k = 0;
		if (A.Num() > 1 && A[0].T == FAsVal::Obj && !A[0].O->bFunc) { T.This = A[0]; T.Method = A[1]; k = 2; } else { T.Fn = A.Num() ? A[0] : FAsVal(); k = 1; }
		const double Ms = A.IsValidIndex(k) ? V.ToNum(A[k]) : 0;                          // ms -> ticks at the movie's frame rate, never 0, at most 3,600
		T.Every = FAsVm::FrameTimers() ? double(FMath::Clamp<int64>(FMath::IsNaN(Ms) ? 1 : FMath::RoundToInt64(Ms / 1000 * FMath::Max(1.f, V.Swf->FrameRate)), 1, 3600)) : FMath::IsNaN(Ms) ? 1.0 : FMath::Max(1.0, Ms);
		T.Next = V.TimerNow() + T.Every;
		for (int32 i = k + 1; i < A.Num(); ++i) T.Args.Add(A[i]);
		V.Timers.Add(T); return FAsVal::Of(double(T.Id));
	}; };
	Fn(Global, TEXT("setInterval"), Interval(false)); Fn(Global, TEXT("setTimeout"), Interval(true));
	auto Clear = [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { const int32 Id = A.Num() ? V.ToInt(A[0]) : 0; V.Timers.RemoveAll([Id](const FTimer& T) { return T.Id == Id; }); return FAsVal(); };
	Fn(Global, TEXT("clearInterval"), Clear); Fn(Global, TEXT("clearTimeout"), Clear);

	Class(TEXT("MovieClip"), nullptr, ClipProto);
	Class(TEXT("TextField"), nullptr, TextProto);
	Class(TEXT("TextFormat"), [](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A)
	{
		static const TCHAR* Names[] = {TEXT("font"), TEXT("size"), TEXT("color"), TEXT("bold"), TEXT("italic"), TEXT("underline"), TEXT("url"), TEXT("target"), TEXT("align"), TEXT("leftMargin"), TEXT("rightMargin"), TEXT("indent"), TEXT("leading")};
		for (int32 i = 0; i < A.Num() && i < 13; ++i) V.Set(This, Names[i], A[i]);
		return FAsVal();
	}, NewObj());
	TSharedPtr<FAsObj> Stage = NewObj(); Global->Put(TEXT("Stage"), FAsVal::Of(Stage));
	Stage->Put(TEXT("width"), FAsVal::Of(Swf->Stage.GetSize().X / 20.0)); Stage->Put(TEXT("height"), FAsVal::Of(Swf->Stage.GetSize().Y / 20.0));
	Stage->Put(TEXT("scaleMode"), FAsVal::Of(FString(TEXT("showAll")))); Stage->Put(TEXT("align"), FAsVal::Of(FString()));
	for (const TCHAR* R : {TEXT("visibleRect"), TEXT("safeRect")})                     // Scaleform extras the menus pin themselves with (GlobalFunc Lock: safeRect x / y = the margin): the whole stage seen; margin Owner->Safe in stage px
	{
		TSharedPtr<FAsObj> O = NewObj(); const bool bVis = FCString::Strcmp(R, TEXT("visibleRect")) == 0; const FVector2D Mg = bVis || !Owner ? FVector2D::ZeroVector : Owner->Safe;
		O->Put(TEXT("x"), FAsVal::Of(Mg.X)); O->Put(TEXT("y"), FAsVal::Of(Mg.Y));
		O->Put(TEXT("width"), FAsVal::Of(Swf->Stage.GetSize().X / 20.0 - 2 * Mg.X)); O->Put(TEXT("height"), FAsVal::Of(Swf->Stage.GetSize().Y / 20.0 - 2 * Mg.Y));
		Stage->Put(R, FAsVal::Of(O));
	}
	Fn(Stage, TEXT("addListener"), [](FAsVm&, const FAsVal&, const TArray<FAsVal>&) { return FAsVal(); });   // the stage never changes size here
	for (const TCHAR* N : {TEXT("Key"), TEXT("Mouse"), TEXT("Selection")})                // input: Key from FSwfPlayer::Key (below); Mouse, Selection: defaults here, wired below
	{
		TSharedPtr<FAsObj> O = NewObj(); Global->Put(N, FAsVal::Of(O));
		for (const TCHAR* F : {TEXT("addListener"), TEXT("removeListener"), TEXT("hide"), TEXT("show"), TEXT("setFocus")}) Fn(O, F, [](FAsVm&, const FAsVal&, const TArray<FAsVal>&) { return FAsVal(); });
		Fn(O, TEXT("isDown"), [](FAsVm&, const FAsVal&, const TArray<FAsVal>&) { return FAsVal::Bo(false); });
		Fn(O, TEXT("getFocus"), [](FAsVm&, const FAsVal&, const TArray<FAsVal>&) { return FAsVal::Nul(); });
	}
	const FAsVal MouseObj = Global->Props.FindRef(TEXT("Mouse"));                      // Mouse: from FSwfPlayer::Mouse
	Fn(MouseObj.O, TEXT("addListener"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { if (A.Num() && A[0].T == FAsVal::Obj && !V.MouseListeners.ContainsByPredicate([&](const FAsVal& L) { return L.O == A[0].O; })) V.MouseListeners.Add(A[0]); return FAsVal::Bo(true); });
	Fn(MouseObj.O, TEXT("getTopMostEntity"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>&) { const TSharedPtr<FSwf::FInst> H = V.Top.Pin(); return H && H->Obj ? FAsVal::Of(H->Obj) : FAsVal(); });   // Scaleform: the deepest clip under the pointer (Top, found in FSwfPlayer::Mouse); the lists' onMouseWheel and a row's press code walk up from it
	Fn(MouseObj.O, TEXT("removeListener"),[](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { return FAsVal::Bo(A.Num() && V.MouseListeners.RemoveAll([&](const FAsVal& L) { return L.O == A[0].O; }) > 0); });
	const FAsVal KeyObj = Global->Props.FindRef(TEXT("Key"));
	Fn(KeyObj.O, TEXT("addListener"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { if (A.Num() && A[0].T == FAsVal::Obj && !V.KeyListeners.ContainsByPredicate([&](const FAsVal& L) { return L.O == A[0].O; })) V.KeyListeners.Add(A[0]); return FAsVal::Bo(true); });
	Fn(KeyObj.O, TEXT("removeListener"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { return FAsVal::Bo(A.Num() && V.KeyListeners.RemoveAll([&](const FAsVal& L) { return L.O == A[0].O; }) > 0); });
	{ static const TPair<const TCHAR*, int32> Kc[] = {{TEXT("BACKSPACE"), 8}, {TEXT("TAB"), 9}, {TEXT("ENTER"), 13}, {TEXT("SHIFT"), 16}, {TEXT("CONTROL"), 17}, {TEXT("CAPSLOCK"), 20}, {TEXT("ESCAPE"), 27}, {TEXT("SPACE"), 32}, {TEXT("PGUP"), 33}, {TEXT("PGDN"), 34}, {TEXT("END"), 35}, {TEXT("HOME"), 36}, {TEXT("LEFT"), 37}, {TEXT("UP"), 38}, {TEXT("RIGHT"), 39}, {TEXT("DOWN"), 40}, {TEXT("INSERT"), 45}, {TEXT("DELETEKEY"), 46}};
	  for (const auto& K : Kc) KeyObj.O->Put(K.Key, FAsVal::Of(double(K.Value))); }   // Key.UP ... (Adobe ActionScript 2.0 Language Reference, Key constants)
	Fn(KeyObj.O, TEXT("isToggled"), [](FAsVm&, const FAsVal&, const TArray<FAsVal>&) { return FAsVal::Bo(false); });   // keys are sent in, no keyboard owned: no toggle state (OpenSky)
	Fn(KeyObj.O, TEXT("getCode"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>&) { return FAsVal::Of(double(V.KeyCode)); });
	Fn(KeyObj.O, TEXT("isDown"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { return FAsVal::Bo(A.Num() && V.KeysDown.Contains(V.ToInt(A[0]))); });
	const FAsVal SelObj = Global->Props.FindRef(TEXT("Selection"));   // focus, Scaleform's way with one controller (focus group 0, mask 1)
	Fn(SelObj.O, TEXT("setFocus"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A)   // a clip or its path; the Selection listeners (CLIK's FocusHandler) hear onSetFocus(old, new, controller 0) (OpenSky as2-input.md)
	{
		FAsVal New = A.Num() && A[0].T == FAsVal::Obj ? A[0] : FAsVal::Nul();
		if (A.Num() && A[0].T == FAsVal::Str) if (FSwf::FInst* I = V.Swf->Find(*V.Root, A[0].S.Replace(TEXT("_level0."), TEXT("")).Replace(TEXT("."), TEXT("/")))) New = FAsVal::Of(V.ClipObj(I));
		const FAsVal Old = V.Focus; V.Focus = New;
		if (Old.T != New.T || Old.O != New.O) for (const FAsVal& L : TArray<FAsVal>(V.SelListeners)) { const FAsVal F = V.Get(L, TEXT("onSetFocus")); if (F.T == FAsVal::Obj && F.O->bFunc) V.CallF(F, L, {Old, New, FAsVal::Of(0.0)}); }
		return FAsVal::Bo(true);
	});
	Fn(SelObj.O, TEXT("addListener"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { if (A.Num() && A[0].T == FAsVal::Obj && !V.SelListeners.ContainsByPredicate([&](const FAsVal& L) { return L.O == A[0].O; })) V.SelListeners.Add(A[0]); return FAsVal::Bo(true); });
	Fn(SelObj.O, TEXT("removeListener"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { return FAsVal::Bo(A.Num() && V.SelListeners.RemoveAll([&](const FAsVal& L) { return L.O == A[0].O; }) > 0); });
	SelObj.O->Put(TEXT("numFocusGroups"), FAsVal::Of(1.0));                            // GFx fields CLIK's focused setter reads (OpenSky as2-input.md): keyboard + mouse = controller 0, one focus group
	{ TSharedPtr<FAsObj> Sys = NewObj(), Cap = NewObj(); Global->Put(TEXT("System"), FAsVal::Of(Sys)); Sys->Put(TEXT("capabilities"), FAsVal::Of(Cap)); Cap->Put(TEXT("numControllers"), FAsVal::Of(1.0)); }
	Fn(SelObj.O, TEXT("getFocus"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>&) { FSwf::FInst* I = V.Focus.T == FAsVal::Obj ? V.InstOf(V.Focus) : nullptr; return I ? FAsVal::Of(V.Path(I)) : FAsVal::Nul(); });   // its target path ("_level0.a.b")
	Fn(SelObj.O, TEXT("findFocus"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>&) { return V.Focus; });
	Fn(SelObj.O, TEXT("getControllerFocusGroup"), [](FAsVm&, const FAsVal&, const TArray<FAsVal>&) { return FAsVal::Of(0.0); });
	Fn(SelObj.O, TEXT("getControllerMaskByFocusGroup"), [](FAsVm&, const FAsVal&, const TArray<FAsVal>&) { return FAsVal::Of(1.0); });

	// MovieClip methods (spec: "MovieClip" in the ActionScript 2 reference: what the code calls)
	auto Me = [](FAsVm& V, const FAsVal& This) { return V.InstOf(This); };
	Fn(ClipProto, TEXT("gotoAndStop"), [Me](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { if (FSwf::FInst* I = Me(V, This)) V.GoTo(I, V.FrameOf(I, A.Num() ? A[0] : FAsVal()), false); return FAsVal(); });
	Fn(ClipProto, TEXT("gotoAndPlay"), [Me](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { if (FSwf::FInst* I = Me(V, This)) V.GoTo(I, V.FrameOf(I, A.Num() ? A[0] : FAsVal()), true); return FAsVal(); });
	Fn(ClipProto, TEXT("play"), [Me](FAsVm& V, const FAsVal& This, const TArray<FAsVal>&) { if (FSwf::FInst* I = Me(V, This)) I->bPlaying = true; return FAsVal(); });
	Fn(ClipProto, TEXT("stop"), [Me](FAsVm& V, const FAsVal& This, const TArray<FAsVal>&) { if (FSwf::FInst* I = Me(V, This)) I->bPlaying = false; return FAsVal(); });
	Fn(ClipProto, TEXT("nextFrame"), [Me](FAsVm& V, const FAsVal& This, const TArray<FAsVal>&) { if (FSwf::FInst* I = Me(V, This)) V.GoTo(I, I->Frame + 1, false); return FAsVal(); });
	Fn(ClipProto, TEXT("prevFrame"), [Me](FAsVm& V, const FAsVal& This, const TArray<FAsVal>&) { if (FSwf::FInst* I = Me(V, This)) V.GoTo(I, FMath::Max(0, I->Frame - 1), false); return FAsVal(); });
	Fn(ClipProto, TEXT("getDepth"), [Me](FAsVm& V, const FAsVal& This, const TArray<FAsVal>&) { FSwf::FInst* I = Me(V, This); return I ? FAsVal::Of(double(I->Depth)) : FAsVal(); });
	Fn(ClipProto, TEXT("getNextHighestDepth"), [Me](FAsVm& V, const FAsVal& This, const TArray<FAsVal>&) { FSwf::FInst* I = Me(V, This); int32 D = 0; if (I) for (const TSharedPtr<FSwf::FInst>& K : I->Kids) D = FMath::Max(D, K->Depth + 1); return FAsVal::Of(double(D)); });
	Fn(ClipProto, TEXT("getInstanceAtDepth"), [Me](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { if (FSwf::FInst* I = Me(V, This)) { const int32 D = A.Num() ? V.ToInt(A[0]) : 0; for (const TSharedPtr<FSwf::FInst>& K : I->Kids) if (K->Depth == D) return FAsVal::Of(V.ClipObj(K.Get())); } return FAsVal(); });
	Fn(ClipProto, TEXT("attachMovie"), [Me](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A)
	{
		FSwf::FInst* I = Me(V, This); const uint16* Id = A.Num() ? V.Swf->Exports.Find(V.ToStr(A[0])) : nullptr;
		if (!I || !Id) { V.Miss(TEXT("attachMovie of a symbol not exported here")); return FAsVal(); }
		FSwf::FInst* N = V.AddKid(I, *Id, A.IsValidIndex(1) ? V.ToStr(A[1]) : FString(), A.IsValidIndex(2) ? V.ToInt(A[2]) : 0);
		const TSharedPtr<FAsObj> O = V.ClipObj(N);
		if (A.IsValidIndex(3) && A[3].T == FAsVal::Obj) for (const FString& K : A[3].O->Order) V.Set(FAsVal::Of(O), K, A[3].O->Props[K]);
		TArray<FSwf::FInst*> Born{N}; TArray<TPair<FSwf::FInst*, int32>> Entered;
		V.Swf->GoTo(*N, 0, &Born, &Entered); V.Settle(Born, Entered);
		return FAsVal::Of(O);
	});
	Fn(ClipProto, TEXT("createEmptyMovieClip"), [Me](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A)
	{
		FSwf::FInst* I = Me(V, This); if (!I) return FAsVal();
		return FAsVal::Of(V.ClipObj(V.AddKid(I, 65535, A.Num() ? V.ToStr(A[0]) : FString(), A.IsValidIndex(1) ? V.ToInt(A[1]) : 0)));   // 65535: no symbol (nothing to draw but its kids)
	});
	Fn(ClipProto, TEXT("createTextField"), [Me](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A)
	{
		FSwf::FInst* I = Me(V, This); if (!I) return FAsVal();
		FSwf::FInst* N = V.AddKid(I, 65534, A.Num() ? V.ToStr(A[0]) : FString(), A.IsValidIndex(1) ? V.ToInt(A[1]) : 0);   // 65534: a text field made by code
		N->M.Tx = (A.IsValidIndex(2) ? V.ToNum(A[2]) : 0) * 20; N->M.Ty = (A.IsValidIndex(3) ? V.ToNum(A[3]) : 0) * 20;
		return FAsVal::Of(V.ClipObj(N));
	});
	Fn(ClipProto, TEXT("removeMovieClip"), [Me](FAsVm& V, const FAsVal& This, const TArray<FAsVal>&) { FSwf::FInst* I = Me(V, This); if (I && I->Parent && I->Depth >= 0) V.Dirty(), I->Parent->Kids.RemoveAll([I](const TSharedPtr<FSwf::FInst>& K) { return K.Get() == I; }); return FAsVal(); });
	Fn(ClipProto, TEXT("swapDepths"), [Me](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A)
	{
		FSwf::FInst* I = Me(V, This); if (!I || !I->Parent || !A.Num()) return FAsVal();
		FSwf::FInst* Other = V.InstOf(A[0]); const int32 D = Other ? Other->Depth : FMath::Min(V.ToInt(A[0]), 49151);
		for (const TSharedPtr<FSwf::FInst>& K : I->Parent->Kids) if (K->Depth == D && K.Get() != I) { K->Depth = I->Depth; K->bScriptMade = true; }
		I->Depth = D; I->bScriptMade = true; V.Dirty();
		I->Parent->Kids.Sort([](const TSharedPtr<FSwf::FInst>& X, const TSharedPtr<FSwf::FInst>& Y) { return X->Depth < Y->Depth; });
		return FAsVal();
	});
	Fn(ClipProto, TEXT("getBounds"), [Me](FAsVm& V, const FAsVal& This, const TArray<FAsVal>&)
	{
		FSwf::FInst* I = Me(V, This); TSharedPtr<FAsObj> O = V.NewObj(); const FBox2f B = I ? V.Bounds(*I) : FBox2f(ForceInit);   // ponytail: in its own space whatever space is asked
		O->Put(TEXT("xMin"), FAsVal::Of(B.bIsValid ? B.Min.X / 20.0 : 0)); O->Put(TEXT("xMax"), FAsVal::Of(B.bIsValid ? B.Max.X / 20.0 : 0));
		O->Put(TEXT("yMin"), FAsVal::Of(B.bIsValid ? B.Min.Y / 20.0 : 0)); O->Put(TEXT("yMax"), FAsVal::Of(B.bIsValid ? B.Max.Y / 20.0 : 0));
		return FAsVal::Of(O);
	});
	auto World = [](FSwf::FInst* I) { FSwf::FMat M; for (FSwf::FInst* C = I; C; C = C->Parent) M = FSwf::Mul(C->M, M); return M; };
	Fn(ClipProto, TEXT("localToGlobal"), [Me, World](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A)
	{
		FSwf::FInst* I = Me(V, This); if (!I || !A.Num()) return FAsVal();
		const FVector2f P = World(I).Apply(FVector2f(V.ToNum(V.Get(A[0], TEXT("x"))) * 20, V.ToNum(V.Get(A[0], TEXT("y"))) * 20));
		V.Set(A[0], TEXT("x"), FAsVal::Of(P.X / 20.0)); V.Set(A[0], TEXT("y"), FAsVal::Of(P.Y / 20.0)); return FAsVal();
	});
	Fn(ClipProto, TEXT("globalToLocal"), [Me, World](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A)
	{
		FSwf::FInst* I = Me(V, This); if (!I || !A.Num()) return FAsVal();
		const FVector2f P = Inverse(World(I)).Apply(FVector2f(V.ToNum(V.Get(A[0], TEXT("x"))) * 20, V.ToNum(V.Get(A[0], TEXT("y"))) * 20));
		V.Set(A[0], TEXT("x"), FAsVal::Of(P.X / 20.0)); V.Set(A[0], TEXT("y"), FAsVal::Of(P.Y / 20.0)); return FAsVal();
	});
	auto WBox = [World](FAsVm& V, FSwf::FInst* I) { FBox2f Out(ForceInit); const FBox2f B = V.Bounds(*I); if (!B.bIsValid) return Out; const FSwf::FMat M = World(I); for (const FVector2f& P : {B.Min, B.Max, FVector2f(B.Min.X, B.Max.Y), FVector2f(B.Max.X, B.Min.Y)}) Out += M.Apply(P); return Out; };   // stage twips
	Fn(ClipProto, TEXT("hitTest"), [Me, WBox](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A)   // (x, y, shape) in stage px, or (another clip): boxes, not shapes (OpenSky as2-input.md: as Flash's hitTest does)
	{
		FSwf::FInst* I = Me(V, This); if (!I || !A.Num()) return FAsVal::Bo(false);
		const FBox2f B = WBox(V, I); if (!B.bIsValid) return FAsVal::Bo(false);
		if (FSwf::FInst* O = V.InstOf(A[0])) { const FBox2f Ob = WBox(V, O); return FAsVal::Bo(Ob.bIsValid && B.Intersect(Ob)); }
		return FAsVal::Bo(A.Num() >= 2 && B.IsInside(FVector2f(V.ToNum(A[0]) * 20, V.ToNum(A[1]) * 20)));
	});
	Fn(ClipProto, TEXT("duplicateMovieClip"), [Me](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A)   // a copy of the clip beside it (name, depth, init object), built now
	{
		FSwf::FInst* I = Me(V, This); if (!I || !I->Parent) return FAsVal();
		FSwf::FInst* N = V.AddKid(I->Parent, I->Char, A.Num() ? V.ToStr(A[0]) : FString(), A.IsValidIndex(1) ? V.ToInt(A[1]) : 0);
		N->M = I->M; N->Cx = I->Cx; N->Init = I->Init;
		const TSharedPtr<FAsObj> O = V.ClipObj(N);
		if (A.IsValidIndex(2) && A[2].T == FAsVal::Obj) for (const FString& K : A[2].O->Order) V.Set(FAsVal::Of(O), K, A[2].O->Props[K]);
		TArray<FSwf::FInst*> Born{N}; TArray<TPair<FSwf::FInst*, int32>> Entered;
		V.Swf->GoTo(*N, 0, &Born, &Entered); V.Settle(Born, Entered);
		return FAsVal::Of(O);
	});
	Fn(ClipProto, TEXT("setMask"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>&) { V.Miss(TEXT("MovieClip.setMask")); return FAsVal(); });
	for (const TCHAR* N : {TEXT("setTextFormat"), TEXT("setNewTextFormat")}) Fn(TextProto, N, [](FAsVm&, const FAsVal&, const TArray<FAsVal>&) { return FAsVal(); });   // ponytail: text looks not kept (DrawText uses the field's own font / colour)
	Fn(TextProto, TEXT("getTextFormat"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>&) { return FAsVal::Of(V.NewObj()); });
	Fn(TextProto, TEXT("getNewTextFormat"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>&) { return FAsVal::Of(V.NewObj()); });
	Fn(TextProto, TEXT("SetText"), [](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { V.Set(This, A.IsValidIndex(1) && ToBool(A[1]) ? TEXT("htmlText") : TEXT("text"), A.Num() ? A[0] : FAsVal::Of(FString())); return FAsVal(); });   // GFx extras (text, html?), 595 calls in the menus (OpenSky as2-display-runtime.md)
	Fn(TextProto, TEXT("SetTextHTML"), [](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { V.Set(This, TEXT("htmlText"), A.Num() ? A[0] : FAsVal::Of(FString())); return FAsVal(); });
	for (const TCHAR* N : {TEXT("addListener"), TEXT("removeListener")}) Fn(TextProto, N, [](FAsVm&, const FAsVal&, const TArray<FAsVal>&) { return FAsVal::Bo(true); });   // ponytail: no onScroller (no scrolling text yet)
	Fn(TextProto, TEXT("removeTextField"), [Me](FAsVm& V, const FAsVal& This, const TArray<FAsVal>&) { FSwf::FInst* I = Me(V, This); if (I && I->Parent) I->Parent->Kids.RemoveAll([I](const TSharedPtr<FSwf::FInst>& K) { return K.Get() == I; }); return FAsVal(); });
	TSharedPtr<FAsObj> Ext = NewObj(), Fl = NewObj(), Ei = NewObj();                    // flash.external.ExternalInterface: the bridge to the game (here: our C++)
	Global->Put(TEXT("flash"), FAsVal::Of(Fl)); Fl->Put(TEXT("external"), FAsVal::Of(Ext)); Ext->Put(TEXT("ExternalInterface"), FAsVal::Of(Ei));
	Ei->Put(TEXT("available"), FAsVal::Bo(true)); Global->Put(TEXT("ExternalInterface"), FAsVal::Of(Ei));   // AS2 spells it both ways (OpenSky as2-game-delegate.md)
	{
		TSharedPtr<FAsObj> Geom = NewObj(); Fl->Put(TEXT("geom"), FAsVal::Of(Geom));   // flash.geom.Point(x, y)
		Geom->Put(TEXT("Point"), FAsVal::Of(NewFunc([](FAsVm& V, const FAsVal& This, const TArray<FAsVal>& A) { V.Set(This, TEXT("x"), FAsVal::Of(A.Num() ? V.ToNum(A[0]) : 0.0)); V.Set(This, TEXT("y"), FAsVal::Of(A.IsValidIndex(1) ? V.ToNum(A[1]) : 0.0)); return FAsVal(); })));
	}
	Fn(Ei, TEXT("call"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A)
	{
		if (!V.Owner || !A.Num()) return FAsVal();
		TArray<FString> S; for (int32 i = 1; i < A.Num(); ++i) S.Add(V.ToStr(A[i]));
		V.Owner->GameCalls.Add({V.ToStr(A[0]), S}); 
		if (V.Owner->OnListAsk) for (int32 i = 1; i < A.Num(); ++i) if (A[i].T == FAsVal::Obj && A[i].O->bArray)   // a list handed over: the game fills it inside the call (the movie reads it right after)
		{
			const TSharedPtr<FAsObj> L = A[i].O; V.AskList = L; TArray<TArray<TPair<FString, FSwfPlayer::FArg>>> Rows;
			for (const FAsVal& It : L->Items) { TArray<TPair<FString, FSwfPlayer::FArg>>& R = Rows.AddDefaulted_GetRef(); if (It.T == FAsVal::Obj) for (const FString& K : It.O->Order) if (const FAsVal* P = It.O->Props.Find(K)) { if (P->T == FAsVal::Str) R.Add({K, FSwfPlayer::FArg(P->S)}); else if (P->T == FAsVal::Num || P->T == FAsVal::Bool) R.Add({K, FSwfPlayer::FArg(V.ToNum(*P))}); } }
			V.Owner->OnListAsk(V.ToStr(A[0]), S, Rows);
			for (int32 r = 0; r < Rows.Num(); ++r)                                           // back: changed or new fields onto the row's own object, new rows added
			{
				if (r >= L->Items.Num()) L->Items.Add(FAsVal::Of(V.NewObj()));
				if (L->Items[r].T != FAsVal::Obj) continue;
				if (const FAsVal* T0 = L->Items[r].O->Props.Find(TEXT("text"))) for (const TPair<FString, FSwfPlayer::FArg>& F : Rows[r]) if (F.Key == TEXT("text") && V.ToStr(*T0) != F.Value.S) { L->Items[r] = FAsVal::Of(V.NewObj()); break; }   // another row altogether: a fresh object, nothing of the old one left
				for (const TPair<FString, FSwfPlayer::FArg>& F : Rows[r]) { const FAsVal New = V.ArgVal(F.Value); const FAsVal* Old = L->Items[r].O->Props.Find(F.Key); if (!Old || V.ToStr(*Old) != V.ToStr(New)) L->Items[r].O->Put(F.Key, New); }
			}
			V.Owner->bDirty = true; break;
		}
		return FAsVal();
	});
	Fn(Ei, TEXT("addCallback"), [](FAsVm& V, const FAsVal&, const TArray<FAsVal>& A) { if (A.Num() >= 3) V.Callbacks.Add(V.ToStr(A[0]), {A[1], A[2]}); return FAsVal::Bo(true); });
	Regs4.SetNum(4);
}

FAsVal FAsVm::Run(const uint8* C, int32 Len, FCtx& X)
{
	if (Running == 0) Steps = 0;                                                       // one budget for a call from outside and every call nested in it (OpenSky as2-runtime.md "Bounds")
	++Running; const FAsVal R = RunCode(C, Len, X);
	if (--Running == 0)
		while (Queued.Num()) { const TPair<TWeakPtr<FSwf::FInst>, int32> Q = Queued[0]; Queued.RemoveAt(0); if (TSharedPtr<FSwf::FInst> I = Q.Key.Pin()) RunFrame(I.Get(), Q.Value); }
	return R;
}

FAsVal FAsVm::RunCode(const uint8* C, int32 Len, FCtx& X)
{
	TArray<FAsVal> St; int32 Pc = 0;
	auto Pop = [&St]() { return St.Num() ? St.Pop(EAllowShrinking::No) : FAsVal(); };
	auto Args = [&]() { const int32 N = FMath::Clamp(ToInt(Pop()), 0, 1000); TArray<FAsVal> A; for (int32 i = 0; i < N; ++i) A.Add(Pop()); return A; };
	TArray<FAsVal>& R = X.Regs ? *X.Regs : Regs4;
	while (Pc < Len)
	{
		if (++Steps > 5000000) { Miss(TEXT("code ran over 5,000,000 steps (stopped)")); break; }
		if (St.Num() > 4096) { Miss(TEXT("stack over 4,096 values (stopped)")); break; }   // OpenSky as2-runtime.md "Bounds"
		const uint8 Op = C[Pc++];
		if (Owner && Owner->bTraceCalls && Len == Owner->TraceLen) Owner->Traces.Add(FString::Printf(TEXT("op %02x@%d st%d"), Op, Pc - 1, St.Num()));   // check: each op of functions this long
		if (Op == 0) break;
		int32 L = 0; const uint8* A = C + Pc;
		if (Op >= 0x80) { if (Pc + 2 > Len) break; L = C[Pc] | (C[Pc + 1] << 8); A = C + Pc + 2; Pc += 2 + L; if (Pc > Len) { Miss(TEXT("action record runs past its code (stopped)")); break; } }   // bad bytes never read past the block
		FBits B(A, L);
		switch (Op)
		{
		case 0x06: if (X.Target) X.Target->bPlaying = true; break;                         // play
		case 0x07: if (X.Target) X.Target->bPlaying = false; break;                        // stop
		case 0x81: if (X.Target) GoTo(X.Target, B.U16(), false); break;                    // gotoFrame
		case 0x8c: if (X.Target) { const FString Lb = B.Str(); const int32 F = Swf->Label(*X.Target, Lb); if (F >= 0) GoTo(X.Target, F, false); else Miss(TEXT("frame label ") + Lb); } break;
		case 0x0a: { const double Bv = ToNum(Pop()); St.Add(FAsVal::Of(ToNum(Pop()) + Bv)); break; }   // add (SWF 4)
		case 0x0b: { const double Bv = ToNum(Pop()); St.Add(FAsVal::Of(ToNum(Pop()) - Bv)); break; }
		case 0x0c: { const double Bv = ToNum(Pop()); St.Add(FAsVal::Of(ToNum(Pop()) * Bv)); break; }
		case 0x0d: { const double Bv = ToNum(Pop()); St.Add(FAsVal::Of(ToNum(Pop()) / Bv)); break; }
		case 0x3f: { const double Bv = ToNum(Pop()); St.Add(FAsVal::Of(FMath::Fmod(ToNum(Pop()), Bv))); break; }   // modulo
		case 0x12: St.Add(FAsVal::Bo(!ToBool(Pop()))); break;
		case 0x17: Pop(); break;
		case 0x1c: St.Add(GetVar(X, ToStr(Pop()))); break;
		case 0x1d: { const FAsVal V = Pop(); SetVar(X, ToStr(Pop()), V); break; }
		case 0x26: { const FString T = ToStr(Pop()); if (Owner) Owner->Traces.Add(T); break; }
		case 0x2b: { const FAsVal O = Pop(), Ct = Pop(); bool bIs = false; const FAsVal P = Get(Ct, TEXT("prototype")); for (TSharedPtr<FAsObj> Q = O.T == FAsVal::Obj ? O.O->Proto : nullptr; Q && P.T == FAsVal::Obj; Q = Q->Proto) if (Q == P.O) { bIs = true; break; } St.Add(bIs ? O : FAsVal::Nul()); break; }   // cast
		case 0x3a: { const FString N = ToStr(Pop()); const FAsVal O = Pop(); if (O.T == FAsVal::Obj) { O.O->Props.Remove(N); O.O->Order.Remove(N); } St.Add(FAsVal::Bo(true)); break; }
		case 0x3b: { const FString N = ToStr(Pop()); for (int32 i = X.Scope.Num() - 1; i >= 0; --i) if (X.Scope[i]->Props.Remove(N)) { X.Scope[i]->Order.Remove(N); break; } St.Add(FAsVal::Bo(true)); break; }
		case 0x3c: { const FAsVal V = Pop(); const FString N = ToStr(Pop()); if (X.Act) X.Act->Put(N, V); else SetVar(X, N, V); break; }   // var x = ...
		case 0x41: { const FString N = ToStr(Pop()); if (X.Act) { if (!X.Act->Props.Contains(N)) X.Act->Put(N, FAsVal()); } break; }   // var x
		case 0x3d: { const FString N = ToStr(Pop()); const TArray<FAsVal> Av = Args(); const FAsVal F = GetVar(X, N); if (F.T != FAsVal::Obj || !F.O->bFunc) { Miss(TEXT("function ") + N); St.Add(FAsVal()); } else St.Add(CallF(F, X.This, Av)); break; }   // callFunction: this = the calling code's this (OpenSky as2-runtime.md)
		case 0x52:                                                                            // callMethod
		{
			const FAsVal Nm = Pop(), O = Pop(); const TArray<FAsVal> Av = Args();
			const FString N = Nm.T == FAsVal::Undef ? FString() : ToStr(Nm);
			if (Owner && Owner->bTraceCalls) Owner->Traces.Add(TEXT("call ") + N);
			if (O.T == FAsVal::Obj && O.O->bSuper)                                            // super(...) / super.method(...): on this object
			{
				const FAsVal F = N.IsEmpty() ? O.O->SuperCtor : Get(O, N);
				St.Add(F.T == FAsVal::Obj ? CallF(F, X.This, Av) : FAsVal()); break;
			}
			const FAsVal F = N.IsEmpty() ? O : Get(O, N);
			if (F.T != FAsVal::Obj || !F.O->bFunc) { Miss(TEXT("method ") + N + (O.T == FAsVal::Undef ? TEXT(" (on undefined)") : TEXT(""))); St.Add(FAsVal()); break; }
			St.Add(CallF(F, N.IsEmpty() ? FAsVal() : O, Av)); break;
		}
		case 0x3e: return Pop();
		case 0x40: { const FString N = ToStr(Pop()); const TArray<FAsVal> Av = Args(); const FAsVal Ct = GetVar(X, N); if (Ct.T != FAsVal::Obj) { Miss(TEXT("new ") + N); St.Add(FAsVal::Of(NewObj())); } else St.Add(Construct(Ct, Av)); break; }
		case 0x53: { const FAsVal Nm = Pop(), O = Pop(); const TArray<FAsVal> Av = Args(); const FString N = Nm.T == FAsVal::Undef ? FString() : ToStr(Nm); const FAsVal Ct = N.IsEmpty() ? O : Get(O, N); if (Ct.T != FAsVal::Obj) { Miss(TEXT("new ") + N); St.Add(FAsVal::Of(NewObj())); } else St.Add(Construct(Ct, Av)); break; }
		case 0x42: { const TArray<FAsVal> Av = Args(); St.Add(FAsVal::Of(NewArr(Av))); break; }
		case 0x43: { const int32 N = FMath::Clamp(ToInt(Pop()), 0, 10000); TSharedPtr<FAsObj> O = NewObj(); for (int32 i = 0; i < N; ++i) { const FAsVal V = Pop(); O->Put(ToStr(Pop()), V); } St.Add(FAsVal::Of(O)); break; }
		case 0x44:                                                                            // typeof
		{
			const FAsVal V = Pop(); const TCHAR* T = TEXT("undefined");
			switch (V.T) { case FAsVal::Null: T = TEXT("null"); break; case FAsVal::Bool: T = TEXT("boolean"); break; case FAsVal::Num: T = TEXT("number"); break; case FAsVal::Str: T = TEXT("string"); break;
			case FAsVal::Obj: { FSwf::FInst* I = InstOf(V); T = V.O->bFunc ? TEXT("function") : I && !IsText(I) ? TEXT("movieclip") : TEXT("object"); break; } default: break; }
			St.Add(FAsVal::Of(FString(T))); break;
		}
		case 0x45: { const FAsVal V = Pop(); FSwf::FInst* I = InstOf(V); St.Add(I ? FAsVal::Of(Path(I)) : FAsVal()); break; }
		case 0x47: { const FAsVal Bv = ToPrim(Pop()), Av = ToPrim(Pop()); St.Add(Av.T == FAsVal::Str || Bv.T == FAsVal::Str ? FAsVal::Of(ToStr(Av) + ToStr(Bv)) : FAsVal::Of(ToNum(Av) + ToNum(Bv))); break; }   // add2: both as values first, a string on either side joins (ECMA-262 11.6.1)
		case 0x48: case 0x67:                                                                 // less2, greater
		{
			FAsVal Bv = Pop(), Av = Pop(); if (Op == 0x67) Swap(Av, Bv);
			if (Av.T == FAsVal::Str && Bv.T == FAsVal::Str) St.Add(FAsVal::Bo(Av.S.Compare(Bv.S, ESearchCase::CaseSensitive) < 0));
			else { const double An = ToNum(Av), Bn = ToNum(Bv); St.Add(FMath::IsNaN(An) || FMath::IsNaN(Bn) ? FAsVal() : FAsVal::Bo(An < Bn)); }
			break;
		}
		case 0x49: { const FAsVal Bv = Pop(), Av = Pop(); St.Add(FAsVal::Bo(Eq(Av, Bv))); break; }
		case 0x66: { const FAsVal Bv = Pop(), Av = Pop(); St.Add(FAsVal::Bo(Av.T == Bv.T && Eq(Av, Bv))); break; }
		case 0x4a: St.Add(FAsVal::Of(ToNum(Pop()))); break;
		case 0x4b: St.Add(FAsVal::Of(ToStr(Pop()))); break;
		case 0x4c: { const FAsVal V = St.Num() ? St.Last() : FAsVal(); St.Add(V); break; }
		case 0x4d: { const FAsVal Bv = Pop(), Av = Pop(); St.Add(Bv); St.Add(Av); break; }   // swap
		case 0x4e: { const FString N = ToStr(Pop()); const FAsVal O = Pop(); St.Add(Get(O, N)); break; }
		case 0x4f: { const FAsVal V = Pop(); const FString N = ToStr(Pop()); Set(Pop(), N, V); break; }
		case 0x50: St.Add(FAsVal::Of(ToNum(Pop()) + 1)); break;
		case 0x51: St.Add(FAsVal::Of(ToNum(Pop()) - 1)); break;
		case 0x54: { const FAsVal Ct = Pop(), O = Pop(); bool bIs = false; const FAsVal P = Get(Ct, TEXT("prototype")); for (TSharedPtr<FAsObj> Q = O.T == FAsVal::Obj ? O.O->Proto : nullptr; Q && P.T == FAsVal::Obj; Q = Q->Proto) if (Q == P.O) { bIs = true; break; } St.Add(FAsVal::Bo(bIs)); break; }
		case 0x55: case 0x46:                                                                 // enumerate2 / enumerate (for..in)
		{
			FAsVal O = Pop(); if (Op == 0x46) O = GetVar(X, ToStr(O));
			St.Add(FAsVal::Nul());
			if (O.T == FAsVal::Obj)
			{
				for (const FString& K : O.O->Order) St.Add(FAsVal::Of(K));
				if (O.O->bArray) for (int32 i = 0; i < O.O->Items.Num(); ++i) St.Add(FAsVal::Of(FString::FromInt(i)));
				if (FSwf::FInst* I = InstOf(O)) for (const TSharedPtr<FSwf::FInst>& K : I->Kids) if (!K->Name.IsEmpty()) St.Add(FAsVal::Of(K->Name));
			}
			break;
		}
		case 0x60: { const int32 Bv = ToInt(Pop()); St.Add(FAsVal::Of(double(ToInt(Pop()) & Bv))); break; }
		case 0x61: { const int32 Bv = ToInt(Pop()); St.Add(FAsVal::Of(double(ToInt(Pop()) | Bv))); break; }
		case 0x62: { const int32 Bv = ToInt(Pop()); St.Add(FAsVal::Of(double(ToInt(Pop()) ^ Bv))); break; }
		case 0x63: { const int32 Bv = ToInt(Pop()) & 31; St.Add(FAsVal::Of(double(ToInt(Pop()) << Bv))); break; }
		case 0x64: { const int32 Bv = ToInt(Pop()) & 31; St.Add(FAsVal::Of(double(ToInt(Pop()) >> Bv))); break; }
		case 0x65: { const int32 Bv = ToInt(Pop()) & 31; St.Add(FAsVal::Of(double(uint32(ToInt(Pop())) >> Bv))); break; }
		case 0x69:                                                                            // extends: sub.prototype = new object under super.prototype
		{
			const FAsVal Sup = Pop(), Sub = Pop();
			if (Sub.T == FAsVal::Obj && Sup.T == FAsVal::Obj)
			{
				const FAsVal Sp = Get(Sup, TEXT("prototype")); TSharedPtr<FAsObj> P = NewObj(Sp.T == FAsVal::Obj ? Sp.O : ObjectProto);
				P->Put(TEXT("constructor"), Sup); P->Put(TEXT("__constructor__"), Sup); Sub.O->Put(TEXT("prototype"), FAsVal::Of(P));   // both name the superclass (OpenSky as2-runtime.md)
			}
			break;
		}
		case 0x87: { const uint8 Rg = B.U8(); if (Rg < R.Num()) R[Rg] = St.Num() ? St.Last() : FAsVal(); break; }
		case 0x88: { const int32 N = B.U16(); X.Pool.Reset(); for (int32 i = 0; i < N && !B.bBad; ++i) X.Pool.Add(B.Str()); break; }
		case 0x96:                                                                            // push
			while (B.P < L && !B.bBad)
			{
				const uint8 Ty = B.U8();
				switch (Ty)
				{
				case 0: St.Add(FAsVal::Of(B.Str())); break;
				case 1: { const uint32 U = B.U32(); float F; FMemory::Memcpy(&F, &U, 4); St.Add(FAsVal::Of(double(F))); break; }
				case 2: St.Add(FAsVal::Nul()); break;
				case 3: St.Add(FAsVal()); break;
				case 4: { const uint8 Rg = B.U8(); St.Add(Rg < R.Num() ? R[Rg] : FAsVal()); break; }
				case 5: St.Add(FAsVal::Bo(B.U8() != 0)); break;
				case 6: { const uint32 Hi = B.U32(), Lo = B.U32(); const uint64 U = (uint64(Hi) << 32) | Lo; double D; FMemory::Memcpy(&D, &U, 8); St.Add(FAsVal::Of(D)); break; }   // the high half first
				case 7: St.Add(FAsVal::Of(double(int32(B.U32())))); break;
				case 8: { const uint8 i = B.U8(); St.Add(X.Pool.IsValidIndex(i) ? FAsVal::Of(X.Pool[i]) : FAsVal()); break; }
				case 9: { const uint16 i = B.U16(); St.Add(X.Pool.IsValidIndex(i) ? FAsVal::Of(X.Pool[i]) : FAsVal()); break; }
				default: Miss(FString::Printf(TEXT("push type %d"), Ty)); B.bBad = true; break;
				}
			}
			break;
		case 0x99: Pc += int16(B.U16()); if (Pc < 0 || Pc > Len) { Miss(TEXT("jump out of its code (stopped)")); return FAsVal(); } break;
		case 0x9d: { const int16 Off = int16(B.U16()); if (ToBool(Pop())) Pc += Off; if (Pc < 0 || Pc > Len) { Miss(TEXT("jump out of its code (stopped)")); return FAsVal(); } break; }
		case 0x9b: case 0x8e:                                                                 // defineFunction / defineFunction2
		{
			TSharedPtr<FAsObj> F = NewFunc(); FAsObj& Fo = *F;
			const FString Name = B.Str(); const int32 Np = B.U16();
			if (Op == 0x8e) { Fo.bF2 = true; Fo.NRegs = B.U8(); Fo.Flags = B.U16(); for (int32 i = 0; i < Np; ++i) { const uint8 Rg = B.U8(); Fo.Params.Add({Rg, B.Str()}); } }
			else for (int32 i = 0; i < Np; ++i) Fo.Params.Add({0, B.Str()});
			const int32 Size = B.U16();
			Fo.Code = C + Pc; Fo.Len = FMath::Min(Size, Len - Pc); Fo.Pool = X.Pool; Fo.Scope = X.Scope; Fo.Target = X.Target;
			Pc += Size;
			if (Name.IsEmpty()) St.Add(FAsVal::Of(F)); else if (X.Act) X.Act->Put(Name, FAsVal::Of(F)); else SetVar(X, Name, FAsVal::Of(F));
			break;
		}
		case 0x94: Miss(TEXT("with")); break;
		case 0x83: case 0x9a:                                                                 // getURL / getURL2: only fscommand ("FSCommand:name", argument) goes anywhere: to the game like ExternalInterface.call (OpenSky as2-game-delegate.md)
		{
			FString Url, Arg;
			if (Op == 0x83) { Url = B.Str(); Arg = B.Str(); } else { Arg = ToStr(Pop()); Url = ToStr(Pop()); }
			if (Url.StartsWith(TEXT("FSCommand:"), ESearchCase::IgnoreCase)) { if (Owner) Owner->GameCalls.Emplace(Url.Mid(10), TArray<FString>{Arg}); }
			else Miss(TEXT("getURL ") + Url);
			break;
		}
		case 0x8f: Miss(TEXT("try")); break;
		default: Miss(FString::Printf(TEXT("opcode 0x%02x"), Op)); break;
		}
	}
	return FAsVal();
}

bool FSwfPlayer::Start(const TSharedPtr<FSwf>& Movie)
{
	Swf = Movie; Vm = MakeShared<FAsVm>(); FAsVm& V = *Vm; V.Swf = Movie; V.Owner = this;
	V.Root = MakeShared<FSwf::FInst>(); V.Root->Char = 0; V.Root->Name = TEXT("_level0");
	V.Setup();
	for (const TPair<uint16, TArray<uint8>>& I : Movie->InitActions)                      // init code (classes) first: all of it sits in frame 1 of the main timeline
	{
		FAsVm::FCtx X; X.Target = V.Root.Get(); X.This = FAsVal::Of(V.ClipObj(V.Root.Get())); X.Scope.Add(V.ClipObj(V.Root.Get())); X.Regs = &V.Regs4;
		V.Run(I.Value.GetData(), I.Value.Num(), X);
	}
	V.GoTo(V.Root.Get(), 0, true);
	return true;
}

void FSwfPlayer::Tick(float Dt)
{
	if (!Vm) return;
	FAsVm& V = *Vm; V.Clock += Dt; V.FrameAcc += Dt;
	const float Step = 1.f / FMath::Max(1.f, V.Swf->FrameRate);
	for (int32 n = 0; V.FrameAcc >= Step && n < 4; ++n)                                   // at most 4 frames a tick (catch-up limit)
	{
		V.FrameAcc -= Step;
		TArray<TSharedPtr<FSwf::FInst>> All;
		TFunction<void(const TSharedPtr<FSwf::FInst>&)> Walk = [&](const TSharedPtr<FSwf::FInst>& I) { All.Add(I); for (const TSharedPtr<FSwf::FInst>& K : I->Kids) Walk(K); };
		Walk(V.Root);
		for (const TSharedPtr<FSwf::FInst>& I : All)
		{
			const int32 N = V.Swf->Frames(*I);
			if (I->bPlaying && N > 1 && (I == V.Root || I->Parent)) V.GoTo(I.Get(), (I->Frame + 1) % N, true);   // timelines loop
		}
		for (const TSharedPtr<FSwf::FInst>& I : All)
			if (I->Obj) { const FAsVal F = V.Get(FAsVal::Of(I->Obj), TEXT("onEnterFrame")); if (F.T == FAsVal::Obj && F.O->bFunc) V.CallF(F, FAsVal::Of(I->Obj), {}); }
		++V.Ticks;
		if (FAsVm::FrameTimers()) V.FireTimers();                                         // timers fire from the tick that moves playheads
	}
	if (!FAsVm::FrameTimers()) V.FireTimers();                                            // DK_SWF_FRAME_TIMERS=0: every Tick, on real time
}

bool FSwfPlayer::Call(const FString& Path, const TArray<FArg>& Args, const TArray<TPair<FString, FArg>>& Obj)
{
	if (!Vm) return false;
	FAsVm& V = *Vm; TArray<FString> Parts; Path.ParseIntoArray(Parts, TEXT("."));
	if (!Parts.Num()) return false;
	const bool bGlobal = Parts[0] == TEXT("_global");                                 // "_global.gfx.io.GameDelegate.receiveCall": from the globals (the menus' game callbacks live there)
	FAsVal O = bGlobal ? FAsVal::Of(V.Global) : FAsVal::Of(V.ClipObj(V.Root.Get()));
	for (int32 i = bGlobal ? 1 : 0; i + 1 < Parts.Num(); ++i) O = V.Get(O, Parts[i]);
	const FAsVal F = V.Get(O, Parts.Last());
	if (F.T != FAsVal::Obj || !F.O->bFunc) { V.Miss(TEXT("game call to a function not here: ") + Path); return false; }
	TArray<FAsVal> A; for (const FArg& G : Args) A.Add(G.bUndef ? FAsVal() : G.bStr ? FAsVal::Of(G.S) : FAsVal::Of(G.N));
	if (Obj.Num()) { TSharedPtr<FAsObj> B = V.NewObj(); for (const TPair<FString, FArg>& G : Obj) B->Put(G.Key, G.Value.bUndef ? FAsVal() : G.Value.bStr ? FAsVal::Of(G.Value.S) : FAsVal::Of(G.Value.N)); A.Add(FAsVal::Of(B)); }   // one plain object last (UpdateItemCardInfo's itemInfo)
	V.CallF(F, O, A);
	return true;
}

bool FSwfPlayer::PressListEntry(const FString& List, const FString& Handler, int32 Index)
{
	if (!Vm || Index < 0) return false;
	FAsVm& V = *Vm;
	auto GetPath = [&](const FString& Path) { FAsVal O = FAsVal::Of(V.ClipObj(V.Root.Get())); TArray<FString> Parts; Path.ParseIntoArray(Parts, TEXT(".")); for (const FString& P : Parts) O = V.Get(O, P); return O; };
	const FAsVal Entries = GetPath(List + TEXT(".entryList")), Entry = V.Get(Entries, FString::FromInt(Index));
	FString Parent, Method; if (Entry.T != FAsVal::Obj || !Handler.Split(TEXT("."), &Parent, &Method, ESearchCase::CaseSensitive, ESearchDir::FromEnd)) return false;
	const FAsVal O = GetPath(Parent), F = V.Get(O, Method); if (F.T != FAsVal::Obj || !F.O->bFunc) return false;
	TSharedPtr<FAsObj> Event = V.NewObj(); Event->Put(TEXT("index"), FAsVal::Of(double(Index))); Event->Put(TEXT("entry"), Entry);
	SetValue(List + TEXT(".selectedIndex"), double(Index)); V.CallF(F, O, {FAsVal::Of(Event)}); bDirty = true; return true;
}

bool FSwfPlayer::Answer(const FString& Id, const FArg& Value)
{
	// A game handler's value back to the movie (OpenSky as2-game-delegate.md): Id = the GameCalls argument the delegate put first; only
	// a live GameDelegate.responseHash key gets it (-1 or anything else: the movie wants no answer, or the argument was no id at all).
	if (!Vm || Id == TEXT("-1")) return false;
	FAsVm& V = *Vm;
	FAsVal D = V.Global->Props.FindRef(TEXT("gfx")); for (const TCHAR* P : {TEXT("io"), TEXT("GameDelegate")}) D = V.Get(D, P);
	const FAsVal Hash = D.T == FAsVal::Obj ? V.Get(D, TEXT("responseHash")) : FAsVal();
	if (Hash.T != FAsVal::Obj || V.Get(Hash, Id).T == FAsVal::Undef) return false;
	return Call(TEXT("_global.gfx.io.GameDelegate.receiveResponse"), {FArg(FCString::Atod(*Id)), Value});
}

bool FSwfPlayer::SetNumbers(const FString& Path, const TArray<double>& Values)
{
	if (!Vm) return false;
	FAsVm& V = *Vm; TArray<FString> Parts; Path.ParseIntoArray(Parts, TEXT("."));
	if (!Parts.Num()) return false;
	FAsVal O = FAsVal::Of(V.ClipObj(V.Root.Get()));
	for (int32 i = 0; i + 1 < Parts.Num(); ++i) O = V.Get(O, Parts[i]);
	if (O.T != FAsVal::Obj) { V.Miss(TEXT("numbers to a path not here: ") + Path); return false; }
	TArray<FAsVal> A; for (double N : Values) A.Add(FAsVal::Of(N));
	V.Set(O, Parts.Last(), FAsVal::Of(V.NewArr(A)));
	return true;
}

void FSwfPlayer::Key(int32 Code, bool bDown)
{
	if (!Vm) return;
	FAsVm& V = *Vm; V.KeyCode = Code; if (bDown) V.KeysDown.Add(Code); else V.KeysDown.Remove(Code);
	V.Miss(FString::Printf(TEXT("(info) key sent to %d listeners"), V.KeyListeners.Num()));
	for (const FAsVal& L : TArray<FAsVal>(V.KeyListeners))                          // a copy: a listener may add or remove listeners
	{
		const FAsVal F = V.Get(L, bDown ? TEXT("onKeyDown") : TEXT("onKeyUp"));
		if (F.T == FAsVal::Obj && F.O->bFunc) V.CallF(F, L, {FAsVal::Of(0.0)});   // Scaleform passes the controller index (0)
	}
	if (bDown && bRouteKeys) V.RouteKey(Code);                                         // a press, never a release: one press is one move (OpenSky as2-input.md)
}

// The step CLIK's InputDelegate would do when the movie made none (OpenSky as2-input.md "Focus and menu navigation"): the key as a
// gfx.ui.InputDetails (the movie's own class and NavigationCode values; else a plain object, CLIK's lower-case names: unproven) to the
// outermost clip with handleInput(details, pathToFocus) within 3 levels of the root, else to FocusHandler.instance.handleInput.
// pathToFocus: the clips from below the handler down to the focused clip that have handleInput. A movie with its own
// InputDelegate (racesex_menu) already sends the key down its focus path from its Key listener: nothing more here.
void FAsVm::RouteKey(int32 Code)
{
	auto At = [this](const TCHAR* Dotted) { TArray<FString> P; FString(Dotted).ParseIntoArray(P, TEXT(".")); FAsVal V = FAsVal::Of(Global); for (const FString& N : P) V = Get(V, N); return V; };
	if (At(TEXT("gfx.managers.InputDelegate._instance")).T == FAsVal::Obj) return;
	static const TPair<int32, const TCHAR*> Navs[] = {{38, TEXT("UP")}, {40, TEXT("DOWN")}, {37, TEXT("LEFT")}, {39, TEXT("RIGHT")}, {13, TEXT("ENTER")}, {27, TEXT("ESCAPE")}, {9, TEXT("TAB")}, {36, TEXT("HOME")}, {35, TEXT("END")}, {33, TEXT("PAGE_UP")}, {34, TEXT("PAGE_DOWN")}};
	static const TCHAR* Plain[] = {TEXT("up"), TEXT("down"), TEXT("left"), TEXT("right"), TEXT("enter"), TEXT("escape"), TEXT("tab"), TEXT("home"), TEXT("end"), TEXT("pageUp"), TEXT("pageDown")};
	FAsVal Nav;
	for (int32 i = 0; i < int32(UE_ARRAY_COUNT(Navs)); ++i) if (Navs[i].Key == Code) { Nav = Get(At(TEXT("gfx.ui.NavigationCode")), Navs[i].Value); if (Nav.T == FAsVal::Undef) Nav = FAsVal::Of(FString(Plain[i])); }
	const TArray<FAsVal> Fields = {FAsVal::Of(FString(TEXT("key"))), FAsVal::Of(double(Code)), FAsVal::Of(FString(TEXT("keyDown"))), Nav, FAsVal::Of(0.0)};   // type, code, value, navEquivalent, controllerIdx
	const FAsVal Ctor = At(TEXT("gfx.ui.InputDetails")); FAsVal D;
	if (Ctor.T == FAsVal::Obj && Ctor.O->bFunc) D = Construct(Ctor, Fields);
	else { TSharedPtr<FAsObj> O = NewObj(); static const TCHAR* Names[] = {TEXT("type"), TEXT("code"), TEXT("value"), TEXT("navEquivalent"), TEXT("controllerIdx")}; for (int32 i = 0; i < 5; ++i) O->Put(Names[i], Fields[i]); D = FAsVal::Of(O); }
	auto Handler = [this](FSwf::FInst* I) { if (!I->Obj) return false; const FAsVal F = Get(FAsVal::Of(I->Obj), TEXT("handleInput")); return F.T == FAsVal::Obj && F.O->bFunc; };
	FSwf::FInst* H = nullptr; TArray<FSwf::FInst*> Level{Root.Get()};
	for (int32 d = 0; d < 3 && !H && Level.Num(); ++d)
	{
		TArray<FSwf::FInst*> Next;
		for (FSwf::FInst* I : Level) for (const TSharedPtr<FSwf::FInst>& K : I->Kids) { ClipObj(K.Get()); if (!H && Handler(K.Get())) H = K.Get(); Next.Add(K.Get()); }
		Level = MoveTemp(Next);
	}
	TArray<FAsVal> Fp;
	if (FSwf::FInst* F = Focus.T == FAsVal::Obj ? InstOf(Focus) : nullptr)
	{
		TArray<FSwf::FInst*> Up; for (FSwf::FInst* C = F; C && C != H; C = C->Parent) Up.Add(C);
		if (!H || (Up.Num() && Up.Last()->Parent == H)) for (int32 i = Up.Num() - 1; i >= 0; --i) if (Handler(Up[i])) Fp.Add(FAsVal::Of(Up[i]->Obj));
	}
	if (H) { CallF(Get(FAsVal::Of(H->Obj), TEXT("handleInput")), FAsVal::Of(H->Obj), {D, FAsVal::Of(NewArr(Fp))}); return; }
	const FAsVal Fh = At(TEXT("gfx.managers.FocusHandler.instance"));                  // a getter: reading it makes it
	const FAsVal Hf = Fh.T == FAsVal::Obj ? Get(Fh, TEXT("handleInput")) : FAsVal();
	if (Hf.T == FAsVal::Obj && Hf.O->bFunc) { TSharedPtr<FAsObj> Ev = NewObj(); Ev->Put(TEXT("type"), FAsVal::Of(FString(TEXT("input")))); Ev->Put(TEXT("details"), D); CallF(Hf, Fh, {FAsVal::Of(Ev)}); }   // CLIK's input event shape: unproven
	else Miss(TEXT("(info) key with no handleInput to go to"));
}

static bool SetAt(FAsVm& V, const FString& Path, const FAsVal& Value);   // a value at a dotted path from _root

bool FSwfPlayer::SetRows(const FString& Path, const TArray<TArray<TPair<FString, FArg>>>& Rows)
{
	if (!Vm) return false;
	FAsVm& V = *Vm; TArray<FAsVal> Items;
	for (const TArray<TPair<FString, FArg>>& R : Rows) { TSharedPtr<FAsObj> O = V.NewObj(); for (const TPair<FString, FArg>& F : R) O->Put(F.Key, V.ArgVal(F.Value)); Items.Add(FAsVal::Of(O)); }
	return SetAt(V, Path, FAsVal::Of(V.NewArr(Items)));
}

bool FSwfPlayer::Refill(const TArray<TArray<TPair<FString, FArg>>>& Rows)
{
	const TSharedPtr<FAsObj> L = Vm ? Vm->AskList.Pin() : nullptr; if (!L) return false;
	L->Items.Reset();
	for (const TArray<TPair<FString, FArg>>& R : Rows) { TSharedPtr<FAsObj> O = Vm->NewObj(); for (const TPair<FString, FArg>& F : R) O->Put(F.Key, Vm->ArgVal(F.Value)); L->Items.Add(FAsVal::Of(O)); }
	bDirty = true; return true;
}

bool FSwfPlayer::SetList(const FString& Path, const TArray<FArg>& Values)
{
	if (!Vm) return false;
	TArray<FAsVal> A; for (const FArg& G : Values) A.Add(G.bUndef ? FAsVal() : G.bStr ? FAsVal::Of(G.S) : FAsVal::Of(G.N));
	return SetAt(*Vm, Path, FAsVal::Of(Vm->NewArr(A)));
}

bool FSwfPlayer::SetValue(const FString& Path, const FArg& Value) { return Vm && SetAt(*Vm, Path, Value.bUndef ? FAsVal() : Value.bStr ? FAsVal::Of(Value.S) : FAsVal::Of(Value.N)); }

static bool SetAt(FAsVm& V, const FString& Path, const FAsVal& Value)
{
	TArray<FString> Parts; Path.ParseIntoArray(Parts, TEXT("."));
	if (!Parts.Num()) return false;
	const bool bGlobal = Parts[0] == TEXT("_global");                                 // "_global.StatsMenu.SkillStatsA": a class's static
	FAsVal O = bGlobal ? FAsVal::Of(V.Global) : FAsVal::Of(V.ClipObj(V.Root.Get()));
	for (int32 i = bGlobal ? 1 : 0; i + 1 < Parts.Num(); ++i) O = V.Get(O, Parts[i]);
	if (O.T != FAsVal::Obj) { V.Miss(TEXT("value to a path not here: ") + Path); return false; }
	V.Set(O, Parts.Last(), Value); V.Dirty();
	return true;
}

bool FSwfPlayer::Focus(const FString& Path)
{
	if (!Vm) return false;
	FAsVm& V = *Vm; FAsVal O = FAsVal::Of(V.ClipObj(V.Root.Get())); TArray<FString> Parts; Path.ParseIntoArray(Parts, TEXT("."));
	for (const FString& P : Parts) O = V.Get(O, P);
	const FAsVal Sel = V.Global->Props.FindRef(TEXT("Selection")), F = Sel.T == FAsVal::Obj ? V.Get(Sel, TEXT("setFocus")) : FAsVal();
	if (O.T != FAsVal::Obj || F.T != FAsVal::Obj) { V.Miss(TEXT("focus to a path not here: ") + Path); return false; }
	V.CallF(F, Sel, {O}); return true;                                                 // through Selection, so FocusHandler hears it (OpenSky as2-input.md)
}

static FSwf::FMat StageFit(const FSwf& Swf, int32 W, int32 H);

void FSwfPlayer::Mouse(float X, float Y, int32 W, int32 H, bool bDown)
{
	if (!Vm) return;
	FAsVm& V = *Vm;
	const FSwf::FMat F = StageFit(*V.Swf, W, H); const FVector2f At((X - F.Tx) / F.A, (Y - F.Ty) / F.D);   // screen px -> stage twips
	const bool bMoved = At != V.MouseAt; V.MouseAt = At;
	auto Has = [&V](const FSwf::FInst& I, const TCHAR* N) { if (!I.Obj) return false; const FAsVal Fv = V.Get(FAsVal::Of(I.Obj), N); return Fv.T == FAsVal::Obj && Fv.O->bFunc; };
	auto Handles = [&](const FSwf::FInst& I)                                           // mouse-enabled: any of these (OpenSky as2-input.md "Hit testing"; mouse CLIPACTIONS not kept by the reader yet)
	{
		for (const TCHAR* N : {TEXT("onPress"), TEXT("onRelease"), TEXT("onReleaseOutside"), TEXT("onRollOver"), TEXT("onRollOut"), TEXT("onDragOver"), TEXT("onDragOut")}) if (Has(I, N)) return true;
		return false;
	};
	auto Soft = [&](const FSwf::FInst& I) { return Has(I, TEXT("onMouseDown")) || Has(I, TEXT("onMouseUp")); };   // also mouse-enabled, but its kids are tried first (a menu's holder clip with onMouseDown must not hide its buttons: ponytail, check)
	// The clip under the pointer that has mouse handlers: topmost first; a clip with handlers takes the pointer for all it holds (Flash's
	// button clips). Hit test = its drawn box (ponytail: box, not the exact shape; enough for the menus' list entries).
	TFunction<TSharedPtr<FSwf::FInst>(const TSharedPtr<FSwf::FInst>&, const FSwf::FMat&)> Under = [&](const TSharedPtr<FSwf::FInst>& I, const FSwf::FMat& Up) -> TSharedPtr<FSwf::FInst>
	{
		if (!I->bVisible) return nullptr;
		const FSwf::FMat M = FSwf::Mul(Up, I->M);
		auto Inside = [&]()
		{
			const FBox2f B = V.Bounds(*I); if (!B.bIsValid) return false;
			const float Dt = M.A * M.D - M.B * M.C; if (FMath::Abs(Dt) < 1e-9f) return false;
			const FVector2f Q = At - FVector2f(M.Tx, M.Ty), L((M.D * Q.X - M.C * Q.Y) / Dt, (-M.B * Q.X + M.A * Q.Y) / Dt);   // the pointer in its own space
			return B.IsInside(L);
		};
		if (Handles(*I)) return Inside() ? I : nullptr;
		for (int32 k = I->Kids.Num() - 1; k >= 0; --k) if (TSharedPtr<FSwf::FInst> Hit = Under(I->Kids[k], M)) return Hit;
		return I != V.Root && Soft(*I) && Inside() ? I : nullptr;
	};
	const TSharedPtr<FSwf::FInst> Now = Under(V.Root, FSwf::FMat());
	TFunction<TSharedPtr<FSwf::FInst>(const TSharedPtr<FSwf::FInst>&, const FSwf::FMat&)> Deep = [&](const TSharedPtr<FSwf::FInst>& I, const FSwf::FMat& Up) -> TSharedPtr<FSwf::FInst>   // Mouse.getTopMostEntity: the deepest shown thing under the pointer, handlers or not (a list row's own press code asks which of its parts was hit: an arrow, the tick box)
	{
		if (!I->bVisible) return nullptr;
		const FSwf::FMat M = FSwf::Mul(Up, I->M);
		for (int32 k = I->Kids.Num() - 1; k >= 0; --k) if (TSharedPtr<FSwf::FInst> Hit = Deep(I->Kids[k], M)) return Hit;
		const FBox2f B = V.Bounds(*I); const float Dt = M.A * M.D - M.B * M.C; if (!I->Obj || !B.bIsValid || FMath::Abs(Dt) < 1e-9f) return nullptr;
		const FVector2f Q = At - FVector2f(M.Tx, M.Ty); return B.IsInside(FVector2f((M.D * Q.X - M.C * Q.Y) / Dt, (-M.B * Q.X + M.A * Q.Y) / Dt)) ? I : nullptr;
	};
	V.Top = Deep(V.Root, FSwf::FMat());
	auto Send = [&](const TSharedPtr<FSwf::FInst>& I, const TCHAR* N) { if (I && Has(*I, N)) V.CallF(V.Get(FAsVal::Of(I->Obj), N), FAsVal::Of(I->Obj), {FAsVal::Of(0.0)}); };   // Scaleform passes the mouse index (0)
	const TSharedPtr<FSwf::FInst> Was = V.Hover.Pin();
	if (Now != Was) { Send(Was, TEXT("onRollOut")); V.Hover = Now; Send(Now, TEXT("onRollOver")); }
	auto Tell = [&](const TCHAR* N)                                                    // onMouseMove / Down / Up: the Mouse listeners, then every clip that has one, wherever the pointer is (Flash; OpenSky as2-input.md: tweenmenu's onMouseDown)
	{
		for (const FAsVal& L : TArray<FAsVal>(V.MouseListeners)) { const FAsVal Fv = V.Get(L, N); if (Fv.T == FAsVal::Obj && Fv.O->bFunc) V.CallF(Fv, L, {}); }
		TArray<TSharedPtr<FSwf::FInst>> All; TFunction<void(const TSharedPtr<FSwf::FInst>&)> Walk = [&](const TSharedPtr<FSwf::FInst>& I) { if (I->Obj && I->bVisible) All.Add(I); for (const TSharedPtr<FSwf::FInst>& K : I->Kids) Walk(K); };
		Walk(V.Root);
		for (const TSharedPtr<FSwf::FInst>& I : All) Send(I, N);                         // ponytail: every clip walked per mouse event (fine for menus)
	};
	if (bMoved && bDown && V.bMouseDown) { const TSharedPtr<FSwf::FInst> P = V.Pressed.Pin(); if (P && (P == Now) != (P == Was)) Send(P, P == Now ? TEXT("onDragOver") : TEXT("onDragOut")); }   // the button held: over / out of the pressed clip
	if (bMoved) Tell(TEXT("onMouseMove"));
	if (bDown && !V.bMouseDown) { V.bMouseDown = true; Tell(TEXT("onMouseDown")); V.Pressed = Now; Send(Now, TEXT("onPress")); }
	else if (!bDown && V.bMouseDown)
	{
		V.bMouseDown = false; Tell(TEXT("onMouseUp"));
		const TSharedPtr<FSwf::FInst> P = V.Pressed.Pin(); V.Pressed = nullptr;
		Send(P, P == Now ? TEXT("onRelease") : TEXT("onReleaseOutside"));
	}
	if (Wheel)                                                                         // the wheel (+1 up, -1 down): the Mouse listeners, then every shown clip with onMouseWheel (the menus' lists), each once
	{
		TSet<FAsObj*> Done; const TArray<FAsVal> Arg = {FAsVal::Of(double(Wheel))};
		auto Go = [&](const FAsVal& O) { if (O.T != FAsVal::Obj || Done.Contains(O.O.Get())) return; Done.Add(O.O.Get()); const FAsVal Fv = V.Get(O, TEXT("onMouseWheel")); if (Fv.T == FAsVal::Obj && Fv.O->bFunc) V.CallF(Fv, O, Arg); };
		for (const FAsVal& L : TArray<FAsVal>(V.MouseListeners)) Go(L);
		TArray<TSharedPtr<FSwf::FInst>> All; TFunction<void(const TSharedPtr<FSwf::FInst>&)> Walk = [&](const TSharedPtr<FSwf::FInst>& I) { if (I->Obj && I->bVisible) All.Add(I); for (const TSharedPtr<FSwf::FInst>& K : I->Kids) Walk(K); };
		Walk(V.Root); for (const TSharedPtr<FSwf::FInst>& I : All) Go(FAsVal::Of(I->Obj));
	}
}
int32 FSwfPlayer::Wheel = 0;

FSwf::FInst* FSwfPlayer::Find(const FString& Path) const { return Vm ? (Path.IsEmpty() ? Vm->Root.Get() : Vm->Swf->Find(*Vm->Root, Path)) : nullptr; }

FString FSwfPlayer::Value(const FString& Path) const
{
	if (!Vm) return FString();
	TArray<FString> Parts; Path.ParseIntoArray(Parts, TEXT("."));
	FAsVal O = FAsVal::Of(Vm->ClipObj(Vm->Root.Get()));
	if (Parts.Num() && Parts[0] == TEXT("_global")) { O = FAsVal::Of(Vm->Global); Parts.RemoveAt(0); }   // _global.gfx...: class objects
	for (const FString& P : Parts) O = Vm->Get(O, P);
	return Vm->ToStr(O);
}

static FSwf::FMat StageFit(const FSwf& Swf, int32 W, int32 H)
{
	const FVector2f Sz = Swf.Stage.GetSize(); const float S = FMath::Min(W / Sz.X, H / Sz.Y);   // ponytail: whole stage shown, centred ("showAll"; the game's own scale mode unchecked)
	FSwf::FMat M; M.A = M.D = S; M.Tx = (W - Sz.X * S) / 2 - Swf.Stage.Min.X * S; M.Ty = (H - Sz.Y * S) / 2 - Swf.Stage.Min.Y * S;
	return M;
}

void FSwfPlayer::Render(int32 W, int32 H, TArray<FLinearColor>& Out, TBitArray<>* Rows)
{
	bDirty = false;
	if (!Vm) { Out.Init(FLinearColor::Transparent, W * H); if (Rows) Rows->Init(false, H); return; }
	Vm->Swf->Render(*Vm->Root, StageFit(*Vm->Swf, W, H), W, H, Out, Rows);
}

FBox2f FSwfPlayer::ScreenBox(const FString& Path, int32 W, int32 H) const
{
	FSwf::FInst* I = Find(Path); FBox2f Out(ForceInit);
	if (!I) return Out;
	const FBox2f B = Vm->Bounds(*I); if (!B.bIsValid) return Out;
	FSwf::FMat M = I->M; for (const FSwf::FInst* P = I->Parent; P; P = P->Parent) M = FSwf::Mul(P->M, M);
	M = FSwf::Mul(StageFit(*Vm->Swf, W, H), M);
	for (const FVector2f& C : {B.Min, B.Max, FVector2f(B.Min.X, B.Max.Y), FVector2f(B.Max.X, B.Min.Y)}) Out += M.Apply(C);
	return Out;
}
