(*
  SSEEdit script: water of every exterior cell, every worldspace, to <lab>\water.jsonl.
  Skyrim fills a cell below its water height with water when the cell's "Has Water" flag is set; a cell without
  XCLW uses its worldspace's default water height (WRLD DNAM), written as {"wrld": ...} lines.
  Cell fields: ws, x, y, has (Has Water flag), h (XCLW or "" = worldspace default), type (XCWT water record EDID).
  Water kinds: {"watr": <WATR EDID>, ...its DNAM (visual data: colours, fog) fields flat, xEdit's own names}.
  Run (with the author's local runner, not in this repo): run_xedit.ps1 -Script export_water.pas -DoneLog <lab>\water.log
*)
unit ExportWater;

var
  Lines, Log: TStringList;
  Buf: string;

function Esc(s: string): string;
begin
  Result := StringReplace(StringReplace(s, '\', '\\', [rfReplaceAll]), '"', '\"', [rfReplaceAll]);
end;

procedure Dump(el: IInterface; prefix: string);
var
  i: integer;
  c: IInterface;
  n: string;
begin
  if not Assigned(el) then Exit;
  for i := 0 to ElementCount(el) - 1 do begin
    c := ElementByIndex(el, i);
    n := prefix + Name(c);
    if ElementCount(c) > 0 then Dump(c, n + '\')
    else Buf := Buf + Format(',"%s":"%s"', [Esc(n), Esc(GetEditValue(c))]);
  end;
end;

function Initialize: integer;
begin
  Lines := TStringList.Create;
  Log := TStringList.Create;
end;

function Process(e: IInterface): integer;
var
  ws: string;
begin
  if not IsWinningOverride(e) then Exit;
  if Signature(e) = 'WATR' then begin
    Buf := '';
    Dump(ElementBySignature(e, 'DNAM'), '');
    Lines.Add(Format('{"watr":"%s"%s}', [EditorID(e), Buf]));
    Exit;
  end;
  if Signature(e) = 'WRLD' then begin
    Lines.Add(Format('{"wrld":"%s","h":"%s","type":"%s"}', [EditorID(e),
      GetElementEditValues(e, 'DNAM\Default Water Height'), EditorID(LinksTo(ElementBySignature(e, 'NAM2')))]));
    Exit;
  end;
  if Signature(e) <> 'CELL' then Exit;
  ws := EditorID(LinksTo(ElementByName(e, 'Worldspace')));
  if (ws = '') or not Assigned(ElementByPath(e, 'XCLC')) then Exit;
  Lines.Add(Format('{"ws":"%s","x":%s,"y":%s,"has":%s,"h":"%s","type":"%s"}', [ws,
    GetElementEditValues(e, 'XCLC\X'), GetElementEditValues(e, 'XCLC\Y'),
    GetElementEditValues(e, 'DATA\Has Water'), GetEditValue(ElementBySignature(e, 'XCLW')),
    EditorID(LinksTo(ElementBySignature(e, 'XCWT')))]));
end;

function Finalize: integer;
begin
  Lines.SaveToFile(DataPath + '..\water.jsonl');
  Log.Add(Format('Wrote %d lines', [Lines.Count]));
  Log.Add('DONE');
  Log.SaveToFile(DataPath + '..\water.log');
  Lines.Free;
  Log.Free;
end;

end.
