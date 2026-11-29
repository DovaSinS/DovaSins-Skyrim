(*
  SSEEdit script: every QUST, SCEN, DIAL and INFO (winning override) with every value xEdit shows -> <lab>\quests.txt.
  "<SIG> <load-order id> <edid>" then "  path=value" lines (path = element names joined by '/'); INFO heads also carry
  "topic=<DIAL id>". DumpRefs -Quests checks GameFiles' quest reader against it.
  Run (with the author's local runner, not in this repo): run_xedit.ps1 export_quests.pas <lab>\quests.log
*)
unit ExportQuests;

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
  s, head: string;
begin
  s := Signature(e);
  if (s <> 'QUST') and (s <> 'SCEN') and (s <> 'DIAL') and (s <> 'INFO') then Exit;
  if not IsWinningOverride(e) then Exit;
  head := s + ' ' + IntToHex(GetLoadOrderFormID(e), 8) + ' ' + EditorID(e);
  if s = 'INFO' then head := head + ' topic=' + IntToHex(GetLoadOrderFormID(LinksTo(ElementByName(e, 'Topic'))), 8);
  Lines.Add(head);
  Dump(e, '');
end;

function Finalize: integer;
begin
  Lines.SaveToFile(DataPath + '..\quests.txt');
  Log.Add(IntToStr(Lines.Count) + ' lines');
  Log.Add('DONE');  // the local runner waits for this line
  Log.SaveToFile(DataPath + '..\quests.log');
  Lines.Free; Log.Free;
end;

end.
