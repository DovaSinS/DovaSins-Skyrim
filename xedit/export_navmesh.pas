(*
  SSEEdit script: navmeshes (NAVM, winning overrides) -> <lab>\navmesh.txt. DumpRefs -Navmesh checks GameFiles against it.
  Every NAVM: one line "NAVM <id> <worldspace> <cell x> <cell y> | <NVNM part>=<items> ..." (item counts of each NVNM part).
  NAVMs in Tamriel cells x 1..7, y -15..-9 (Riverwood) also list every value xEdit shows, one "  path=value" line each.
  Run (with the author's local runner, not in this repo): run_xedit.ps1 export_navmesh.pas <lab>\navmesh.log
*)
unit ExportNavmesh;

var
  Lines, Log: TStringList;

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

function Initialize: integer;
begin
  Lines := TStringList.Create;
  Log := TStringList.Create;
end;

function Process(e: IInterface): integer;
var
  cell, nv: IInterface;
  ws, s, xs, ys: string;
  x, y, i: integer;
begin
  if Signature(e) <> 'NAVM' then Exit;
  if not IsWinningOverride(e) then Exit;
  cell := LinksTo(ElementByName(e, 'Cell'));
  ws := EditorID(LinksTo(ElementByName(cell, 'Worldspace')));
  xs := GetElementEditValues(cell, 'XCLC\X');
  ys := GetElementEditValues(cell, 'XCLC\Y');
  x := StrToIntDef(xs, 9999);
  y := StrToIntDef(ys, 9999);
  nv := ElementBySignature(e, 'NVNM');
  s := 'NAVM ' + IntToHex(GetLoadOrderFormID(e), 8) + ' ' + ws + ' ' + xs + ' ' + ys + ' |';
  for i := 0 to ElementCount(nv) - 1 do
    s := s + ' ' + Name(ElementByIndex(nv, i)) + '=' + IntToStr(ElementCount(ElementByIndex(nv, i)));
  Lines.Add(s);
  if (ws = 'Tamriel') and (x >= 1) and (x <= 7) and (y >= -15) and (y <= -9) then Dump(e, '');
end;

function Finalize: integer;
begin
  Lines.SaveToFile(DataPath + '..\navmesh.txt');
  Log.Add(Format('%d lines', [Lines.Count]));
  Log.Add('DONE');  // the local runner waits for this line
  Log.SaveToFile(DataPath + '..\navmesh.log');
  Lines.Free; Log.Free;
end;

end.
