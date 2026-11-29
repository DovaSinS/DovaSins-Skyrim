(*
  SSEEdit script: AI packages (winning overrides) -> <lab>\packages.txt. DumpRefs -Packages checks GameFiles against it.
  "NPC <ach id> <npc id> <npc edid> <cell x> <cell y> persistent=0|1 | <package ids>" for every placed NPC_ in Tamriel cells
  x 1..7, y -15..-9 (Riverwood; cell from each actor's position) and in interiors located in RiverwoodLocation (cell x y = -1),
  then every value xEdit shows ("  path=value") of each package they use, its template, and the template's template.
  "LINK <ref id>" + its Linked References values, for every REFR/ACHR in those cells that has some (patrols, linked-ref places).
  "MOVT <id> <edid>" + every value of each movement type; "RACE <id> <edid>" + its *MV (default movement type) values.
  "GMST <id> <edid>" + its values (game settings); "WEAP / SPEL / MGEF / PROJ / AVIF / RELA <id> <edid>" + their values; "ITEM <sig> <id> <edid>" + DATA / ENIT / YNAM / ZNAM (ARMO: DNAM) for items; "LOCK <ref id>" + XLOC values for every locked placed ref; RACE also its DATA values; "PLAYER <edid> race=<id>" for the player NPC_ (00000007); "NPCSTATS <id> <edid>" + ACBS/DNAM/AIDT/Items values for the player and the dumped NPCs.
  Last: "PACK <id> <edid>" for every package in the game (count check).
  Run (with the author's local runner, not in this repo): run_xedit.ps1 export_packages.pas <lab>\packages.log
*)
unit ExportPackages;

var
  Lines, Done, All, Log: TStringList;

procedure Dump(e: IInterface; prefix: string);
var
  i: integer;
  c: IInterface;
begin
  for i := 0 to ElementCount(e) - 1 do begin
    c := ElementByIndex(e, i);
    if ElementCount(c) > 0 then Dump(c, prefix + '/' + Name(c))
    else Lines.Add('  ' + prefix + '/' + Name(c) + '=' + GetEditValue(c));
  end;
end;

procedure DumpPack(p: IInterface);
var
  id: string;
  t: IInterface;
begin
  if not Assigned(p) then Exit;
  p := WinningOverride(p);
  id := IntToHex(GetLoadOrderFormID(p), 8);
  if Done.IndexOf(id) >= 0 then Exit;
  Done.Add(id);
  Lines.Add('PACKAGE ' + id + ' ' + EditorID(p));
  Dump(p, '');
  t := LinksTo(ElementByPath(p, 'PKCU\Package Template'));
  if Assigned(t) then DumpPack(t);
end;

procedure DumpStats(n: IInterface);   // NPC_ ACBS + DNAM values (skills, health / magicka / stamina offsets), once per NPC_
var
  id: string;
begin
  id := IntToHex(GetLoadOrderFormID(n), 8);
  if Done.IndexOf('S' + id) >= 0 then Exit;
  Done.Add('S' + id);
  Lines.Add('NPCSTATS ' + id + ' ' + EditorID(n));
  Dump(ElementBySignature(n, 'ACBS'), '/ACBS');
  Dump(ElementBySignature(n, 'DNAM'), '/DNAM');
  Dump(ElementBySignature(n, 'AIDT'), '/AIDT');
  Dump(ElementByName(n, 'Items'), '/Items');
  Dump(ElementByName(n, 'Actor Effects'), '/Spells');
end;

function InRiverwood(cell: IInterface): boolean;   // an interior whose location (XLCN) or a parent of it (PNAM) is RiverwoodLocation
var
  l: IInterface;
  i: integer;
begin
  Result := False;
  if Assigned(LinksTo(ElementByName(cell, 'Worldspace'))) then Exit;   // exteriors go by grid
  l := LinksTo(ElementBySignature(cell, 'XLCN'));
  for i := 0 to 9 do begin
    if not Assigned(l) then Exit;
    if EditorID(l) = 'RiverwoodLocation' then begin Result := True; Exit; end;
    l := LinksTo(ElementBySignature(l, 'PNAM'));
  end;
end;

function Initialize: integer;
begin
  Lines := TStringList.Create; Done := TStringList.Create; All := TStringList.Create; Log := TStringList.Create;
end;

function Process(e: IInterface): integer;
var
  cell, base, list: IInterface;
  ws, s: string;
  x, y, i: integer;
begin
  if Signature(e) = 'PACK' then begin
    if IsWinningOverride(e) then All.Add('PACK ' + IntToHex(GetLoadOrderFormID(e), 8) + ' ' + EditorID(e));
    Exit;
  end;
  if not IsWinningOverride(e) then Exit;
  if Pos(Signature(e), ' MISC ARMO ALCH INGR BOOK AMMO KEYM SLGM SCRL ') > 0 then begin   // items: only what picking up needs
    Lines.Add('ITEM ' + Signature(e) + ' ' + IntToHex(GetLoadOrderFormID(e), 8) + ' ' + EditorID(e));
    Dump(ElementBySignature(e, 'DATA'), '/DATA'); Dump(ElementBySignature(e, 'ENIT'), '/ENIT'); if (Signature(e) = 'ARMO') and Assigned(ElementBySignature(e, 'DNAM')) then Lines.Add('  /DNAM=' + GetEditValue(ElementBySignature(e, 'DNAM')));
    if Assigned(ElementBySignature(e, 'YNAM')) then Lines.Add('  /YNAM=' + GetEditValue(ElementBySignature(e, 'YNAM')));
    if Assigned(ElementBySignature(e, 'ZNAM')) then Lines.Add('  /ZNAM=' + GetEditValue(ElementBySignature(e, 'ZNAM')));
    Exit;
  end;
  if (Signature(e) = 'SPEL') or (Signature(e) = 'MGEF') or (Signature(e) = 'PROJ') then begin Lines.Add(Signature(e) + ' ' + IntToHex(GetLoadOrderFormID(e), 8) + ' ' + EditorID(e)); Dump(e, ''); Exit; end;
  if Signature(e) = 'WEAP' then begin Lines.Add('WEAP ' + IntToHex(GetLoadOrderFormID(e), 8) + ' ' + EditorID(e)); Dump(e, ''); Exit; end;
  if Signature(e) = 'RELA' then begin Lines.Add('RELA ' + IntToHex(GetLoadOrderFormID(e), 8) + ' ' + EditorID(e)); Dump(e, ''); Exit; end;   // relationships (who helps whom)
  if Signature(e) = 'AVIF' then begin Lines.Add('AVIF ' + IntToHex(GetLoadOrderFormID(e), 8) + ' ' + EditorID(e)); Dump(e, ''); Exit; end;   // actor values (skills: AVSK)
  if Signature(e) = 'GMST' then begin Lines.Add('GMST ' + IntToHex(GetLoadOrderFormID(e), 8) + ' ' + EditorID(e)); Dump(e, ''); Exit; end;
  if (Signature(e) = 'NPC_') and (GetLoadOrderFormID(e) = $7) then begin
    Lines.Add('PLAYER ' + EditorID(e) + ' race=' + IntToHex(GetLoadOrderFormID(LinksTo(ElementBySignature(e, 'RNAM'))), 8));
    DumpStats(e);
  end;
  if Signature(e) = 'MOVT' then begin Lines.Add('MOVT ' + IntToHex(GetLoadOrderFormID(e), 8) + ' ' + EditorID(e)); Dump(e, ''); Exit; end;
  if Signature(e) = 'RACE' then begin
    Lines.Add('RACE ' + IntToHex(GetLoadOrderFormID(e), 8) + ' ' + EditorID(e));
    for i := 0 to ElementCount(e) - 1 do
      if Pos('MV - ', Name(ElementByIndex(e, i))) > 0 then Lines.Add('  /' + Name(ElementByIndex(e, i)) + '=' + GetEditValue(ElementByIndex(e, i)));
    Dump(ElementBySignature(e, 'DATA'), '/DATA');
    Dump(ElementByName(e, 'Actor Effects'), '/Spells');
    Exit;
  end;
  if (Signature(e) <> 'ACHR') and (Signature(e) <> 'REFR') then Exit;
  if Assigned(ElementBySignature(e, 'XLOC')) then begin Lines.Add('LOCK ' + IntToHex(GetLoadOrderFormID(e), 8)); Dump(ElementBySignature(e, 'XLOC'), '/XLOC'); end;   // locked refs: lock level, key, flags
  cell := LinksTo(ElementByName(e, 'Cell'));
  ws := EditorID(LinksTo(ElementByName(cell, 'Worldspace')));
  x := Floor(StrToFloatDef(GetElementEditValues(e, 'DATA\Position\X'), 0) / 4096);   // by position: persistent actors sit in the world's persistent cell
  y := Floor(StrToFloatDef(GetElementEditValues(e, 'DATA\Position\Y'), 0) / 4096);
  if not ((ws = 'Tamriel') and (x >= 1) and (x <= 7) and (y >= -15) and (y <= -9)) and not InRiverwood(cell) then Exit;
  list := ElementByName(e, 'Linked References');
  if Assigned(list) then begin Lines.Add('LINK ' + IntToHex(GetLoadOrderFormID(e), 8)); Dump(list, ''); end;
  if Signature(e) <> 'ACHR' then Exit;
  base := WinningOverride(LinksTo(ElementByPath(e, 'NAME')));
  if Signature(base) <> 'NPC_' then Exit;
  list := ElementByName(base, 'Packages');
  s := 'NPC ' + IntToHex(GetLoadOrderFormID(e), 8) + ' ' + IntToHex(GetLoadOrderFormID(base), 8) + ' ' + EditorID(base) + ' ' + IntToStr(x) + ' ' + IntToStr(y) + ' persistent=' + IntToStr(Integer(GetIsPersistent(e))) + ' |';
  for i := 0 to ElementCount(list) - 1 do
    s := s + ' ' + IntToHex(GetLoadOrderFormID(LinksTo(ElementByIndex(list, i))), 8);
  Lines.Add(s);
  DumpStats(base);
  for i := 0 to ElementCount(list) - 1 do DumpPack(LinksTo(ElementByIndex(list, i)));
end;

function Finalize: integer;
begin
  Lines.AddStrings(All);
  Lines.SaveToFile(DataPath + '..\packages.txt');
  Log.Add(Format('%d lines, %d packages dumped, %d packages in all', [Lines.Count, Done.Count, All.Count]));
  Log.Add('DONE');  // the local runner waits for this line
  Log.SaveToFile(DataPath + '..\packages.log');
  Lines.Free; Done.Free; All.Free; Log.Free;
end;

end.
