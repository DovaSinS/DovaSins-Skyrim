(*
  SSEEdit script: where every placed model sits, for DovahKin's Models tree (hold > town > place > models).
  Writes <lab>\places_raw.jsonl, one line per cell and one per placed object with a model:
    cell: {"c":key,"n":"<cell name>","ws":"<worldspace>","x":X,"y":Y,"hold":"<hold name>","path":"<town>|<place>"}
    ref:  {"k":key,"m":"<model>","b":"<base EditorID>","p":[x,y,z],"r":[x,y,z],"s":scale}
  Also <lab>\world_lights.jsonl, one line per placed light (LIGH base, with or without a model, inside and out):
    {"form":hex8,"base":"<EditorID>","ws":"<worldspace>","cell":"<interior cell>","pos":[x,y,z],"rot":[x,y,z],"radius":r,
     "rgb":[r,g,b],"fade":f,"flags":n,"fov":deg,"falloff":e,"disabled":0/1,"parent":hex8,"pdis":0/1,"opposite":0/1}
    radius = the ref's XRDS when it has one, else the base's; parent/pdis/opposite = enable parent, as export_playable.pas.
  key = interior cell EditorID, or "<worldspace>:<x>,<y>" for an exterior cell (refs by position, so persistent ones count).
  path = the cell's location (XLCN) and its Parent Locations (PNAM) up to the *HoldLocation, as EditorIDs
  (a local helper, stagekit.places, not in this repo, turns "WhiterunBreezehomeLocation" into "Whiterun Breezehome").
  Own script (not export_playable.pas): that one is fingerprinted by a local helper (rebuild.py, not in this repo) and filters for one area.
  Run (with the author's local runner, not in this repo): run_xedit.ps1 -Script export_places.pas -DoneLog <lab>\places_raw.log
*)
unit ExportPlaces;

var
  Lines, Log, Lights: TStringList;

function Initialize: integer;
begin
  Lines := TStringList.Create;
  Log := TStringList.Create;
  Lights := TStringList.Create;
end;

function Q(s: string): string;     // safe inside a JSON string
begin
  Result := StringReplace(StringReplace(s, '\', '/', [rfReplaceAll]), '"', '''', [rfReplaceAll]);
end;

function CellOf(v: double): integer;   // floor(v / 4096) without Math.Floor
begin
  Result := Trunc(v / 4096);
  if (v < 0) and (Result * 4096 <> v) then Result := Result - 1;
end;

function PlaceName(r: IInterface): string;   // EditorID: the work copy has no strings files, so FULL names read as errors (not "Name": xEdit has its own)
begin
  Result := EditorID(r);
end;

function N(s: string): string;     // a missing number stays valid JSON
begin
  Result := s;
  if Result = '' then Result := '0';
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

procedure DoLight(e, base: IInterface);
var
  cell, par: IInterface;
  ws, ic, radius: string;
  pdis: integer;
begin
  cell := LinksTo(ElementByName(e, 'Cell'));
  ws := ''; ic := '';
  if Assigned(cell) then ws := EditorID(LinksTo(ElementByName(cell, 'Worldspace')));
  if Assigned(cell) and (ws = '') then ic := EditorID(cell);
  radius := GetElementEditValues(e, 'XRDS');
  if radius = '' then radius := GetElementEditValues(base, 'DATA\Radius');
  par := LinksTo(ElementByPath(e, 'XESP\Reference'));
  pdis := 0;  // no short-circuit in xEdit's script engine, so no GetIsInitiallyDisabled(nil)
  if Assigned(par) then pdis := B(GetIsInitiallyDisabled(par));
  Lights.Add(Format('{"form":"%s","base":"%s","ws":"%s","cell":"%s","pos":[%s,%s,%s],"rot":[%s,%s,%s],"radius":%s,"rgb":[%s,%s,%s],' +
                    '"fade":%s,"flags":%s,"fov":%s,"falloff":%s,"disabled":%d,"parent":"%s","pdis":%d,"opposite":%d}', [
    IntToHex(FormID(e), 8), Q(EditorID(base)), ws, Q(ic),
    N(GetElementEditValues(e, 'DATA\Position\X')), N(GetElementEditValues(e, 'DATA\Position\Y')), N(GetElementEditValues(e, 'DATA\Position\Z')),
    N(GetElementEditValues(e, 'DATA\Rotation\X')), N(GetElementEditValues(e, 'DATA\Rotation\Y')), N(GetElementEditValues(e, 'DATA\Rotation\Z')),
    N(radius), N(GetElementEditValues(base, 'DATA\Color\Red')), N(GetElementEditValues(base, 'DATA\Color\Green')),
    N(GetElementEditValues(base, 'DATA\Color\Blue')), N(GetElementEditValues(base, 'FNAM')),
    IntToStr(GetElementNativeValues(base, 'DATA\Flags')), N(GetElementEditValues(base, 'DATA\FOV')),
    N(GetElementEditValues(base, 'DATA\Falloff Exponent')), B(GetIsInitiallyDisabled(e)), RefId(par), pdis,
    B(GetElementEditValues(e, 'XESP\Flags\Set Enable State to Opposite of Parent') = '1')]));
end;

procedure DoCell(e: IInterface);
var
  loc: IInterface;
  ws, key, path, hold: string;
  i, x, y: integer;
begin
  ws := EditorID(LinksTo(ElementByName(e, 'Worldspace')));
  x := 0; y := 0;
  if ws = '' then key := EditorID(e)
  else begin
    if not Assigned(ElementByPath(e, 'XCLC')) then Exit;      // the persistent cell: its refs go by position
    x := GetElementNativeValues(e, 'XCLC\X');
    y := GetElementNativeValues(e, 'XCLC\Y');
    key := ws + ':' + IntToStr(x) + ',' + IntToStr(y);
  end;
  if key = '' then Exit;
  path := ''; hold := '';
  loc := LinksTo(ElementBySignature(e, 'XLCN'));
  for i := 0 to 10 do begin
    if not Assigned(loc) then Break;
    if Pos('HoldLocation', EditorID(loc)) > 0 then begin hold := PlaceName(loc); Break; end;
    if path = '' then path := Q(PlaceName(loc)) else path := Q(PlaceName(loc)) + '|' + path;
    loc := LinksTo(ElementBySignature(loc, 'PNAM'));
  end;
  Lines.Add(Format('{"c":"%s","n":"%s","ws":"%s","x":%d,"y":%d,"hold":"%s","path":"%s"}',
    [Q(key), Q(PlaceName(e)), ws, x, y, Q(hold), path]));
end;

function Process(e: IInterface): integer;
var
  cell, base, f: IInterface;
  ws, key, model, scale: string;
  mi: integer;
begin
  if not IsWinningOverride(e) then Exit;
  if Signature(e) = 'CELL' then begin DoCell(e); Exit; end;
  if Signature(e) <> 'REFR' then Exit;
  if GetIsDeleted(e) then Exit;
  f := GetFile(e);                                     // same dummy-master guard as export_playable.pas
  mi := FormID(e) div 16777216;
  if mi < MasterCount(f) then
    if RecordCount(MasterByIndex(f, mi)) < 2 then Exit;
  base := BaseRecord(e);
  if Signature(base) = 'LIGH' then DoLight(e, base);
  model := GetElementEditValues(base, 'Model\MODL');
  if model = '' then Exit;
  cell := LinksTo(ElementByName(e, 'Cell'));
  if not Assigned(cell) then Exit;
  ws := EditorID(LinksTo(ElementByName(cell, 'Worldspace')));
  if ws = '' then key := EditorID(cell)
  else key := ws + ':' + IntToStr(CellOf(GetElementNativeValues(e, 'DATA\Position\X'))) + ',' +
              IntToStr(CellOf(GetElementNativeValues(e, 'DATA\Position\Y')));
  scale := GetElementEditValues(e, 'XSCL');
  if scale = '' then scale := '1';
  Lines.Add(Format('{"k":"%s","m":"%s","b":"%s","p":[%s,%s,%s],"r":[%s,%s,%s],"s":%s}', [
    Q(key), Q(model), Q(EditorID(base)),
    GetElementEditValues(e, 'DATA\Position\X'), GetElementEditValues(e, 'DATA\Position\Y'), GetElementEditValues(e, 'DATA\Position\Z'),
    GetElementEditValues(e, 'DATA\Rotation\X'), GetElementEditValues(e, 'DATA\Rotation\Y'), GetElementEditValues(e, 'DATA\Rotation\Z'),
    scale]));
end;

function Finalize: integer;
begin
  Lines.SaveToFile(DataPath + '..\places_raw.jsonl');
  Lights.SaveToFile(DataPath + '..\world_lights.jsonl');
  Log.Add(Format('Wrote %d lines, %d lights', [Lines.Count, Lights.Count]));
  Log.Add('DONE');  // the local runner waits for this line
  Log.SaveToFile(DataPath + '..\places_raw.log');
  Lines.Free;
  Log.Free;
  Lights.Free;
end;

end.
