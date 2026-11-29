(*
  SSEEdit script: dump every placed object with a model in WhiterunWorld (all) and in Tamriel
  within the Whiterun cell range (x 0..10, y -5..2, tested by position so persistent refs count)
  to <lab>\playable_refs_raw.jsonl. Filtering (peacetime, markers, LOD stand-ins) is done
  afterwards by a local Python helper (not in this repo) so the raw export never has to be re-run to change a rule.
  Fields: form, base, sig (base record type), model, ws, pos, rot (degrees, as xEdit shows), scale,
  disabled, parent, pdis (parent initially disabled), opposite, persistent, vwd (Visible When Distant), door (XTEL destination ref).
  Headless: SSEEdit64.exe -IKnowWhatImDoing -D:"<lab>\data\" -P:"<lab>\plugins.txt"
            -autoload -script:"export_playable.pas"   (waits for DONE in the .log, then is closed)
*)
unit ExportPlayable;

// <lab>\region_params.txt: optional, written by local helpers (run_regions.py / region_params.py, not in this repo) (lab = the folder holding data\):
  //   line 1 "out=<jsonl path>", line 2 "ws=<worldspaces taken whole, comma separated>", then one "x,y" per Tamriel cell.
  //   Missing file = the Whiterun build: Tamriel x 0..10, y -5..2 + WhiterunWorld -> playable_refs_raw.jsonl.
  //   A line "int=<cell EDIDs, comma separated>" = interior mode: only those interior cells (ws = cell EDID),
  //   plus lights.jsonl and cells.jsonl next to the out file (region_params.py --interior, a local helper). "int=*" = every interior cell.

var
  Lines, Log, Cells, CellSeen, CellOut, LightOut: TStringList;
  OutPath, WsList, IntList: string;

function ParamPath: string;
begin
  Result := DataPath + '..\region_params.txt';
end;

function Initialize: integer;
var
  p: TStringList;
  i, x, y: integer;
begin
  Lines := TStringList.Create;
  Log := TStringList.Create;
  Cells := TStringList.Create;
  Cells.Sorted := True;
  CellSeen := TStringList.Create;
  CellSeen.Sorted := True;
  CellOut := TStringList.Create;
  LightOut := TStringList.Create;
  IntList := '';
  OutPath := DataPath + '..\playable_refs_raw.jsonl';
  WsList := ',WhiterunWorld,';
  if FileExists(ParamPath) then begin
    p := TStringList.Create;
    p.LoadFromFile(ParamPath);
    OutPath := Copy(p[0], 5, 1000);
    WsList := ',' + Copy(p[1], 4, 1000) + ',';
    for i := 2 to p.Count - 1 do
      if Copy(p[i], 1, 4) = 'int=' then IntList := ',' + Copy(p[i], 5, 1000) + ','
      else if p[i] <> '' then Cells.Add(p[i]);
    p.Free;
  end else
    for x := 0 to 10 do
      for y := -5 to 2 do
        Cells.Add(IntToStr(x) + ',' + IntToStr(y));
end;

function CellOf(v: double): integer;   // floor(v / 4096) without Math.Floor
begin
  Result := Trunc(v / 4096);
  if (v < 0) and (Result * 4096 <> v) then Result := Result - 1;
end;

function B(v: boolean): integer;
begin
  Result := 0;
  if v then Result := 1;
end;

function RefId(r: IInterface): string;
begin
  Result := '';
  if Assigned(r) then Result := IntToHex(FormID(r), 8);
end;

procedure InteriorExtras(e, cell: IInterface; edid: string);   // interior mode only: cell lighting once, lights always
var
  base: IInterface;
begin
  if CellSeen.IndexOf(edid) < 0 then begin
    CellSeen.Add(edid);
    CellOut.Add(Format('{"cell":"%s","ltmp":"%s","ambient":[%s,%s,%s]}', [edid,
      EditorID(LinksTo(ElementBySignature(cell, 'LTMP'))), GetElementEditValues(cell, 'XCLL\Ambient Color\Red'),
      GetElementEditValues(cell, 'XCLL\Ambient Color\Green'), GetElementEditValues(cell, 'XCLL\Ambient Color\Blue')]));
  end;
  base := BaseRecord(e);
  if Signature(base) <> 'LIGH' then Exit;
  LightOut.Add(Format('{"form":"%s","base":"%s","cell":"%s","pos":[%s,%s,%s],"radius":%s,"rgb":[%s,%s,%s],"fade":%s,"flags":%s,"disabled":%d}', [
    IntToHex(FormID(e), 8), EditorID(base), edid,
    GetElementEditValues(e, 'DATA\Position\X'), GetElementEditValues(e, 'DATA\Position\Y'), GetElementEditValues(e, 'DATA\Position\Z'),
    GetElementEditValues(base, 'DATA\Radius'),
    GetElementEditValues(base, 'DATA\Color\Red'), GetElementEditValues(base, 'DATA\Color\Green'), GetElementEditValues(base, 'DATA\Color\Blue'),
    GetElementEditValues(base, 'FNAM'), IntToStr(GetElementNativeValues(base, 'DATA\Flags')), B(GetIsInitiallyDisabled(e))]));
end;

function Process(e: IInterface): integer;
var
  cell, base, par, f: IInterface;
  ws, model, scale: string;
  mi: integer;
  px, py: double;
  pdis: integer;
begin
  if Signature(e) <> 'REFR' then Exit;
  if not IsWinningOverride(e) then Exit;
  if GetIsDeleted(e) then Exit;
  f := GetFile(e);                                     // FormID is file-relative: top byte = index in f's masters
  mi := FormID(e) div 16777216;
  if mi < MasterCount(f) then                          // nested: the script engine doesn't short-circuit
    if RecordCount(MasterByIndex(f, mi)) < 2 then Exit;  // edits a record of a header-only dummy master (made by a local helper, mods.py, not in this repo)
  cell := LinksTo(ElementByName(e, 'Cell'));
  if not Assigned(cell) then Exit;
  ws := EditorID(LinksTo(ElementByName(cell, 'Worldspace')));
  if IntList <> '' then begin
    if (ws <> '') or (EditorID(cell) = '') then Exit;   // interior mode: listed interior cells only (or all, int=*)
    if (IntList <> ',*,') and (Pos(',' + EditorID(cell) + ',', IntList) = 0) then Exit;
    ws := EditorID(cell);
    InteriorExtras(e, cell, ws);
  end else if ws = 'Tamriel' then begin
    px := GetElementNativeValues(e, 'DATA\Position\X');
    py := GetElementNativeValues(e, 'DATA\Position\Y');
    if (Cells.Count > 0) and (Cells.IndexOf(IntToStr(CellOf(px)) + ',' + IntToStr(CellOf(py))) < 0) then Exit;
  end else if (ws = '') or ((WsList <> ',*,') and (Pos(',' + ws + ',', WsList) = 0)) then Exit;   // ws '' = interior; ws=* = every worldspace

  base := BaseRecord(e);
  model := GetElementEditValues(base, 'Model\MODL');
  if model = '' then Exit;
  scale := GetElementEditValues(e, 'XSCL');
  if scale = '' then scale := '1';
  par := LinksTo(ElementByPath(e, 'XESP\Reference'));
  pdis := 0;  // xEdit's script engine doesn't short-circuit, so no GetIsInitiallyDisabled(nil)
  if Assigned(par) then pdis := B(GetIsInitiallyDisabled(par));

  Lines.Add(Format('{"form":"%s","base":"%s","sig":"%s","model":"%s","ws":"%s","pos":[%s,%s,%s],"rot":[%s,%s,%s],"scale":%s,' +
                   '"disabled":%d,"parent":"%s","pdis":%d,"opposite":%d,"persistent":%d,"vwd":%d,"door":"%s"}', [
    IntToHex(FormID(e), 8), EditorID(base), Signature(base), StringReplace(model, '\', '/', [rfReplaceAll]), ws,
    GetElementEditValues(e, 'DATA\Position\X'), GetElementEditValues(e, 'DATA\Position\Y'), GetElementEditValues(e, 'DATA\Position\Z'),
    GetElementEditValues(e, 'DATA\Rotation\X'), GetElementEditValues(e, 'DATA\Rotation\Y'), GetElementEditValues(e, 'DATA\Rotation\Z'),
    scale, B(GetIsInitiallyDisabled(e)), RefId(par), pdis,
    B(GetElementEditValues(e, 'XESP\Flags\Set Enable State to Opposite of Parent') = '1'),
    B(GetIsPersistent(e)), B(GetIsVisibleWhenDistant(e)), RefId(LinksTo(ElementByPath(e, 'XTEL\Door')))]));
end;

function Finalize: integer;
begin
  if IntList <> '' then begin
    LightOut.SaveToFile(ExtractFilePath(OutPath) + 'lights.jsonl');
    CellOut.SaveToFile(ExtractFilePath(OutPath) + 'cells.jsonl');
  end;
  Lines.SaveToFile(OutPath);
  Log.Add(Format('Wrote %d refs from %d cells', [Lines.Count, Cells.Count]));
  Log.Add('DONE');
  Log.SaveToFile(ChangeFileExt(OutPath, '.log'));
  Lines.Free;
  Log.Free;
  Cells.Free;
  CellSeen.Free;
  CellOut.Free;
  LightOut.Free;
end;

end.
