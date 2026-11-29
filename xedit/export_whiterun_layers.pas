(*
  SSEEdit script: dump terrain texture layers + vertex colours for the same Tamriel cells as
  export_whiterun_land.pas, to <lab>\whiterun_layers.jsonl, one line per cell:
    x, y, vclr (raw hex, 33x33 RGB), layers: [q (0 BL,1 BR,2 TL,3 TR), layer (-1 = base), tex (diffuse
    path), vtxt (raw hex: per point uint16 position 0..288 in the 17x17 quadrant, uint16, float32 opacity)]
  Run (with the author's local runner, not in this repo): scripts\run_xedit.ps1 export_whiterun_layers.pas <lab>\whiterun_layers.jsonl
*)
unit ExportWhiterunLayers;

const
  WorldEditorID = 'Tamriel';

var
  Lines, Log, Cells: TStringList;
  OutPath: string;
  OtherWs: boolean;   // region_params line 2 "ws=*": every worldspace except Tamriel, each line gets "ws"

function LoadCells(name: string): string;   // -> output path; fills Cells (default: the Whiterun box)
var
  p: TStringList;
  i, x, y: integer;
begin
  Cells := TStringList.Create;
  Cells.Sorted := True;
  OtherWs := False;
  Result := DataPath + '..\whiterun_' + name + '.jsonl';
  if FileExists(DataPath + '..\region_params.txt') then begin
    p := TStringList.Create;
    p.LoadFromFile(DataPath + '..\region_params.txt');
    Result := ExtractFilePath(Copy(p[0], 5, 1000)) + name + '.jsonl';   // next to the region's refs
    OtherWs := (p.Count > 1) and (p[1] = 'ws=*');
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
  OutPath := LoadCells('layers');
  Lines := TStringList.Create;
  Log := TStringList.Create;
end;

function Diffuse(ltex: IInterface): string;
begin
  Result := StringReplace(GetElementEditValues(LinksTo(ElementByPath(ltex, 'TNAM')), 'Textures (RGB/A)\TX00'), '\', '/', [rfReplaceAll]);
end;

function Process(e: IInterface): integer;
var
  cell, layers, ly, hdr: IInterface;
  x, y, i: integer;
  s, vtxt, ws: string;
begin
  if Signature(e) <> 'LAND' then Exit;
  if not IsWinningOverride(e) then Exit;
  cell := LinksTo(ElementByName(e, 'Cell'));
  if not Assigned(cell) then Exit;
  ws := EditorID(LinksTo(ElementByName(cell, 'Worldspace')));
  if OtherWs then begin
    if (ws = WorldEditorID) or (ws = '') then Exit;
  end else if ws <> WorldEditorID then Exit;
  x := GetElementNativeValues(cell, 'XCLC\X');
  y := GetElementNativeValues(cell, 'XCLC\Y');
  if (Cells.Count > 0) and (Cells.IndexOf(IntToStr(x) + ',' + IntToStr(y)) < 0) then Exit;   // no cells listed = every cell

  layers := ElementByName(e, 'Layers');
  s := '';
  for i := 0 to ElementCount(layers) - 1 do begin
    ly := ElementByIndex(layers, i);
    hdr := ElementBySignature(ly, 'BTXT');
    vtxt := '';
    if not Assigned(hdr) then begin
      hdr := ElementBySignature(ly, 'ATXT');
      vtxt := GetEditValue(ElementBySignature(ly, 'VTXT'));
    end;
    if not Assigned(hdr) then Continue;
    if s <> '' then s := s + ',';
    s := s + Format('{"q":%d,"layer":%d,"tex":"%s","vtxt":"%s"}', [
      Integer(GetElementNativeValues(hdr, 'Quadrant')), Integer(GetElementNativeValues(hdr, 'Layer')),
      Diffuse(LinksTo(ElementByPath(hdr, 'Texture'))), vtxt]);
  end;
  s := Format('{"x":%d,"y":%d,"vhgt":"%s","vclr":"%s","layers":[%s]}', [   // heights too: one xEdit run for all terrain
    x, y, GetEditValue(ElementBySignature(e, 'VHGT')), GetEditValue(ElementBySignature(e, 'VCLR')), s]);
  if OtherWs then s := '{"ws":"' + ws + '",' + Copy(s, 2, Length(s));
  Lines.Add(s);
end;

function Finalize: integer;
begin
  Lines.SaveToFile(OutPath);
  Log.Add(Format('Wrote %d cells', [Lines.Count]));
  Log.Add('DONE');
  Log.SaveToFile(ChangeFileExt(OutPath, '.log'));
  Lines.Free;
  Log.Free;
end;

end.
