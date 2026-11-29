(*
  SSEEdit script: Skyrim's grass, winning records (mods win by load order) -> <lab>\grass.jsonl:
    {"ltex": id, "edid", "tex" (diffuse, as layers.jsonl has it), "grass": [{"id", "edid", "model", "data": {DATA field: value}}]}
    {"ws", "x", "y", "l": [[q, layer, ltex id], ...]}     one line per exterior LAND: which LTEX each layer paints
  The game scatters an LTEX's grass wherever it is painted; layers.jsonl (export_whiterun_layers.pas) has the paint.
  Run (with the author's local runner, not in this repo): run_xedit.ps1 export_grass.pas <lab>\grass.log
*)
unit ExportGrass;

var
  Lines, Log: TStringList;

function Esc(s: string): string;
begin
  Result := StringReplace(StringReplace(s, '\', '/', [rfReplaceAll]), '"', '''', [rfReplaceAll]);
end;

function Id(e: IInterface): string;
begin
  Result := IntToHex(GetLoadOrderFormID(e), 8);
end;

function Grass(g: IInterface): string;
var
  d, f: IInterface;
  i: integer;
  s: string;
begin
  g := WinningOverride(g);
  d := ElementBySignature(g, 'DATA');
  s := '';
  for i := 0 to ElementCount(d) - 1 do begin
    f := ElementByIndex(d, i);
    if Pos('Unknown', Name(f)) > 0 then Continue;
    if s <> '' then s := s + ',';
    s := s + '"' + Esc(Name(f)) + '":"' + Esc(GetEditValue(f)) + '"';
  end;
  Result := Format('{"id":"%s","edid":"%s","model":"%s","data":{%s}}', [
    Id(g), EditorID(g), Esc(GetElementEditValues(g, 'Model\MODL')), s]);
end;

function Initialize: integer;
begin
  Lines := TStringList.Create;
  Log := TStringList.Create;
end;

function Process(e: IInterface): integer;
var
  cell, layers, ly, hdr, list: IInterface;
  i: integer;
  s: string;
begin
  if not IsWinningOverride(e) then Exit;
  if Signature(e) = 'LTEX' then begin
    list := ElementBySignature(e, 'GNAM');
    s := '';
    for i := 0 to ElementCount(list) - 1 do begin
      if s <> '' then s := s + ',';
      s := s + Grass(LinksTo(ElementByIndex(list, i)));
    end;
    Lines.Add(Format('{"ltex":"%s","edid":"%s","tex":"%s","grass":[%s]}', [Id(e), EditorID(e),
      Esc(GetElementEditValues(LinksTo(ElementByPath(e, 'TNAM')), 'Textures (RGB/A)\TX00')), s]));
    Exit;
  end;
  if Signature(e) <> 'LAND' then Exit;
  cell := LinksTo(ElementByName(e, 'Cell'));
  if not Assigned(cell) then Exit;
  layers := ElementByName(e, 'Layers');
  s := '';
  for i := 0 to ElementCount(layers) - 1 do begin
    ly := ElementByIndex(layers, i);
    hdr := ElementBySignature(ly, 'BTXT');
    if not Assigned(hdr) then hdr := ElementBySignature(ly, 'ATXT');
    if not Assigned(hdr) then Continue;
    if not Assigned(LinksTo(ElementByPath(hdr, 'Texture'))) then Continue;   // no LTEX = the default ground, no grass
    if s <> '' then s := s + ',';
    s := s + Format('[%d,%d,"%s"]', [Integer(GetElementNativeValues(hdr, 'Quadrant')),
      Integer(GetElementNativeValues(hdr, 'Layer')), Id(LinksTo(ElementByPath(hdr, 'Texture')))]);
  end;
  Lines.Add(Format('{"ws":"%s","x":%d,"y":%d,"l":[%s]}', [EditorID(LinksTo(ElementByName(cell, 'Worldspace'))),
    Integer(GetElementNativeValues(cell, 'XCLC\X')), Integer(GetElementNativeValues(cell, 'XCLC\Y')), s]));
end;

function Finalize: integer;
begin
  Lines.SaveToFile(DataPath + '..\grass.jsonl');
  Log.Add(Format('Wrote %d lines', [Lines.Count]));
  Log.Add('DONE');
  Log.SaveToFile(DataPath + '..\grass.log');
  Lines.Free;
  Log.Free;
end;

end.
