(*
  SSEEdit script: dump every placed actor (ACHR, winning override) in every worldspace and interior to
  <lab>\npcs_raw.jsonl, plus the NPC_ records they use to <lab>\npc_bases.jsonl, their outfits to <lab>\npc_outfits.jsonl. Filtering is done afterwards by a local Python helper (not in this repo).
  ACHR fields: form, base (EDID), bsig (NPC_ or LVLN), ws (interior: cell EDID, int=1), cell, pos, rot,
  disabled, parent, pdis, opposite, persistent.
  NPC_ fields (placed bases + their template chains): id (FormID without load-order byte), file (defining plugin), base, race, female, tpl (template NPC/leveled list), packages (PKID EDIDs), voice, outfit.
  Run (with the author's local runner, not in this repo): run_xedit.ps1 -Script export_npcs.pas -DoneLog <lab>\npcs_raw.log
*)
unit ExportNpcs;

var
  Lines, Bases, Seen, Log, Outfits: TStringList;

function Initialize: integer;
begin
  Lines := TStringList.Create;
  Bases := TStringList.Create;
  Seen := TStringList.Create;
  Seen.Sorted := True;
  Log := TStringList.Create;
  Outfits := TStringList.Create;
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

function Packages(n: IInterface): string;
var
  l: IInterface;
  i: integer;
begin
  Result := '';
  l := ElementByName(n, 'Packages');
  for i := 0 to ElementCount(l) - 1 do begin
    if Result <> '' then Result := Result + ',';
    Result := Result + '"' + EditorID(LinksTo(ElementByIndex(l, i))) + '"';
  end;
end;

function Arma(a: IInterface): string;   // one armor addon: races + male/female worn model
var
  l: IInterface;
  i: integer;
  races: string;
begin
  races := '"' + EditorID(LinksTo(ElementBySignature(a, 'RNAM'))) + '"';
  l := ElementByName(a, 'Additional Races');
  for i := 0 to ElementCount(l) - 1 do
    races := races + ',"' + EditorID(LinksTo(ElementByIndex(l, i))) + '"';
  Result := Format('{"races":[%s],"m":"%s","f":"%s"}', [races,
    StringReplace(GetElementEditValues(a, 'Male Biped Model\MOD2'), '\', '/', [rfReplaceAll]),
    StringReplace(GetElementEditValues(a, 'Female Biped Model\MOD3'), '\', '/', [rfReplaceAll])]);
end;

function Join(a, b: string): string;
begin
  Result := a;
  if (a <> '') and (b <> '') then Result := a + ',';
  Result := Result + b;
end;

function Items(it: IInterface): string;   // ARMO -> one item; LVLI "Use All" -> every entry, else its first entry
var
  l, arms: IInterface;
  i, n: integer;
  a: string;
begin
  Result := '';
  if Signature(it) = 'LVLI' then begin
    l := ElementByName(it, 'Leveled List Entries');
    n := ElementCount(l);
    if (n > 1) and (GetElementEditValues(it, 'LVLF\Use All') <> '1') then n := 1;   // ponytail: no level/random roll
    for i := 0 to n - 1 do
      Result := Join(Result, Items(LinksTo(ElementByPath(ElementByIndex(l, i), 'LVLO\Reference'))));
    Exit;
  end;
  if Signature(it) <> 'ARMO' then Exit;
  arms := ElementByName(it, 'Armature');
  a := '';
  for i := 0 to ElementCount(arms) - 1 do
    a := Join(a, Arma(LinksTo(ElementByIndex(arms, i))));
  Result := Format('{"armo":"%s","arma":[%s]}', [EditorID(it), a]);
end;

procedure AddOutfit(o: IInterface);
var
  l: IInterface;
  i: integer;
  s: string;
begin
  if not Assigned(o) then Exit;
  if Seen.IndexOf('OTFT:' + EditorID(o)) >= 0 then Exit;
  Seen.Add('OTFT:' + EditorID(o));
  l := ElementByName(o, 'INAM - Items');
  s := '';
  for i := 0 to ElementCount(l) - 1 do
    s := Join(s, Items(LinksTo(ElementByIndex(l, i))));
  Outfits.Add(Format('{"outfit":"%s","items":[%s]}', [EditorID(o), s]));
end;

procedure AddBase(n: IInterface);
var
  edid: string;
  t: IInterface;
begin
  edid := EditorID(n);
  if Seen.IndexOf(edid) >= 0 then Exit;
  Seen.Add(edid);
  if Signature(n) = 'LVLN' then begin                  // ponytail: leveled NPC list -> its first entry, no level roll
    t := LinksTo(ElementByPath(ElementByIndex(ElementByName(n, 'Leveled List Entries'), 0), 'LVLO\Reference'));
    if Assigned(t) then AddBase(t);
    Bases.Add(Format('{"id":"","file":"","base":"%s","race":"","female":0,"tpl":"%s","packages":[],"voice":"","outfit":""}',
      [edid, EditorID(t)]));
    Exit;
  end;
  if Signature(n) <> 'NPC_' then Exit;
  AddOutfit(LinksTo(ElementBySignature(n, 'DOFT')));
  if Assigned(LinksTo(ElementBySignature(n, 'TPLT'))) then AddBase(LinksTo(ElementBySignature(n, 'TPLT')));
  Bases.Add(Format('{"id":"%s","file":"%s","base":"%s","race":"%s","female":%d,"tpl":"%s","packages":[%s],"voice":"%s","outfit":"%s"}', [
    IntToHex(FormID(n) mod 16777216, 8), GetFileName(GetFile(MasterOrSelf(n))), edid, EditorID(LinksTo(ElementBySignature(n, 'RNAM'))),
    B(GetElementEditValues(n, 'ACBS\Flags\Female') = '1'),
    EditorID(LinksTo(ElementBySignature(n, 'TPLT'))), Packages(n),
    EditorID(LinksTo(ElementBySignature(n, 'VTCK'))), EditorID(LinksTo(ElementBySignature(n, 'DOFT')))]));
end;

function Process(e: IInterface): integer;
var
  cell, base, par: IInterface;
  ws: string;
  int, pdis: integer;
begin
  if Signature(e) <> 'ACHR' then Exit;
  if not IsWinningOverride(e) then Exit;
  if GetIsDeleted(e) then Exit;
  cell := LinksTo(ElementByName(e, 'Cell'));
  if not Assigned(cell) then Exit;
  ws := EditorID(LinksTo(ElementByName(cell, 'Worldspace')));
  int := 0;
  if ws = '' then begin
    ws := EditorID(cell);
    int := 1;
  end;
  base := BaseRecord(e);
  AddBase(base);
  par := LinksTo(ElementByPath(e, 'XESP\Reference'));
  pdis := 0;
  if Assigned(par) then pdis := B(GetIsInitiallyDisabled(par));
  Lines.Add(Format('{"form":"%s","base":"%s","bsig":"%s","ws":"%s","int":%d,"cell":"%s","pos":[%s,%s,%s],"rot":[%s,%s,%s],' +
                   '"disabled":%d,"parent":"%s","pdis":%d,"opposite":%d,"persistent":%d}', [
    IntToHex(FormID(e), 8), EditorID(base), Signature(base), ws, int, EditorID(cell),
    GetElementEditValues(e, 'DATA\Position\X'), GetElementEditValues(e, 'DATA\Position\Y'), GetElementEditValues(e, 'DATA\Position\Z'),
    GetElementEditValues(e, 'DATA\Rotation\X'), GetElementEditValues(e, 'DATA\Rotation\Y'), GetElementEditValues(e, 'DATA\Rotation\Z'),
    B(GetIsInitiallyDisabled(e)), RefId(par), pdis,
    B(GetElementEditValues(e, 'XESP\Flags\Set Enable State to Opposite of Parent') = '1'), B(GetIsPersistent(e))]));
end;

function Finalize: integer;
begin
  Lines.SaveToFile(DataPath + '..\npcs_raw.jsonl');
  Bases.SaveToFile(DataPath + '..\npc_bases.jsonl');
  Outfits.SaveToFile(DataPath + '..\npc_outfits.jsonl');
  Log.Add(Format('Wrote %d actors, %d NPC bases', [Lines.Count, Bases.Count]));
  Log.Add('DONE');
  Log.SaveToFile(DataPath + '..\npcs_raw.log');
  Lines.Free; Bases.Free; Outfits.Free; Seen.Free; Log.Free;
end;

end.
