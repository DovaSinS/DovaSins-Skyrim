(*
  SSEEdit script: dump raw terrain heights (LAND VHGT) for the Tamriel cells under Whiterun to
  <lab>\whiterun_land.jsonl: {"x":cellX,"y":cellY,"vhgt":"<hex bytes>"}.
  In SSEEdit 4.1.5 VHGT has no child fields (an old probe script, not in this repo, showed ElementCount = 0); its edit value
  is the raw bytes: float32 offset, 33x33 signed byte deltas, 3 unused. A local helper (land_decode.py, not in this repo) decodes them.
  WhiterunWorld's own LAND is only 7 stale cells that don't cover the town, so take Tamriel's,
  over the cell range the town's objects span (x 0..10, y -5..2).
  Run (with the author's local runner, not in this repo): scripts\run_xedit.ps1 export_whiterun_land.pas <lab>\whiterun_land.jsonl
*)
unit ExportWhiterunLand;

const
  WorldEditorID = 'Tamriel';

var
  Lines, Log, Cells: TStringList;
  OutPath: string;

function LoadCells(name: string): string;   // -> output path; fills Cells (default: the Whiterun box)
var
  p: TStringList;
  i, x, y: integer;
begin
  Cells := TStringList.Create;
  Cells.Sorted := True;
  Result := DataPath + '..\whiterun_' + name + '.jsonl';
  if FileExists(DataPath + '..\region_params.txt') then begin
    p := TStringList.Create;
    p.LoadFromFile(DataPath + '..\region_params.txt');
    Result := ExtractFilePath(Copy(p[0], 5, 1000)) + name + '.jsonl';   // next to the region's refs
    for i := 2 to p.Count - 1 do
      if p[i] <> '' then Cells.Add(p[i]);
    p.Free;
  end else
    for x := 0 to 10 do
      for y := -5 to 2 do
        Cells.Add(IntToStr(x) + ',' + IntToStr(y));
end;


function Initialize: integer;
begin
  OutPath := LoadCells('land');
  Lines := TStringList.Create;
  Log := TStringList.Create;
end;

function Process(e: IInterface): integer;
var
  cell, vhgt: IInterface;
  x, y: integer;
begin
  if Signature(e) <> 'LAND' then Exit;
  if not IsWinningOverride(e) then Exit;
  cell := LinksTo(ElementByName(e, 'Cell'));
  if not Assigned(cell) then Exit;
  if EditorID(LinksTo(ElementByName(cell, 'Worldspace'))) <> WorldEditorID then Exit;
  x := GetElementNativeValues(cell, 'XCLC\X');
  y := GetElementNativeValues(cell, 'XCLC\Y');
  if Cells.IndexOf(IntToStr(x) + ',' + IntToStr(y)) < 0 then Exit;
  vhgt := ElementBySignature(e, 'VHGT');
  if not Assigned(vhgt) then begin
    Log.Add('no VHGT: ' + Name(e));
    Exit;
  end;
  Lines.Add(Format('{"x":%s,"y":%s,"vhgt":"%s"}', [
    IntToStr(x), IntToStr(y), GetEditValue(vhgt)]));
end;

function Finalize: integer;
begin
  Lines.SaveToFile(OutPath);
  Log.Add(Format('Wrote %d cells', [Lines.Count]));
  Log.Add('DONE');  // the local runner waits for this line
  Log.SaveToFile(ChangeFileExt(OutPath, '.log'));
  Lines.Free;
  Log.Free;
end;

end.
