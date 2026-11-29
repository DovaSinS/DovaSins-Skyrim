(*
  SSEEdit script: Skyrim's light moods to <lab>\lighting.jsonl, one line per record, every field flat ("path":"value"):
    {"kind":"cell","id":<interior cell EDID>,"ltmp":<its lighting template>, ...its XCLL fields}
    {"kind":"ltmp","id":<LGTM EDID>, ...its DATA fields}
    {"kind":"wthr","id":<WTHR EDID>, ...its colour (NAM0), fog (FNAM) and directional ambient (Directional Ambient Lighting Colors) fields}
  Field names are xEdit's own, so nothing is guessed here; a local helper (lighting.py, not in this repo) picks what it needs.
  Also <lab>\weather.jsonl (ue5 DumpRefs -Weather): every WTHR, CLMT, REGN, SPGD, WATR, IMGS, IMAD record whole, {"sig":..,"id":<EDID>,"form":<load-order FormID>,...},
  and {"sig":"WRLD","id":..,"climate":<CLMT EDID>,"water":<WATR EDID>,"parent":<WRLD EDID>,"PNAM..":parent flags}; a repeated name gets #1, #2.. (xEdit's order).
  Run (with the author's local runner, not in this repo): run_xedit.ps1 -Script export_lighting.pas -DoneLog <lab>\lighting.log
*)
unit ExportLighting;

var
  Lines, Log, Weather: TStringList;
  Buf: string;

function Esc(s: string): string;
begin
  Result := StringReplace(StringReplace(s, '\', '\\', [rfReplaceAll]), '"', '\"', [rfReplaceAll]);
end;

function Key(el: IInterface; i: integer): string;
var
  j, k: integer;
begin
  Result := Name(ElementByIndex(el, i));
  k := 0;
  for j := 0 to i - 1 do if Name(ElementByIndex(el, j)) = Result then k := k + 1;
  if k > 0 then Result := Result + '#' + IntToStr(k);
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
    n := prefix + Key(el, i);
    if ElementCount(c) > 0 then Dump(c, n + '\')
    else Buf := Buf + Format(',"%s":"%s"', [Esc(n), Esc(GetEditValue(c))]);
  end;
end;

function Initialize: integer;
begin
  Lines := TStringList.Create;
  Log := TStringList.Create;
  Weather := TStringList.Create;
end;

function Process(e: IInterface): integer;
var
  s: string;
begin
  if not IsWinningOverride(e) then Exit;
  s := Signature(e);
  Buf := '';
  if (s = 'REFR') then begin                                               // placed lights: the ref's own radius (XRDS) and emittance (XEMI)
    if Signature(BaseRecord(e)) <> 'LIGH' then Exit;
    Weather.Add(Format('{"sig":"REFR","id":"%s","form":"%s","base":"%s","XRDS":"%s","XEMI":"%s"}', [EditorID(e), IntToHex(GetLoadOrderFormID(e), 8), EditorID(BaseRecord(e)), GetElementEditValues(e, 'XRDS'), GetElementEditValues(e, 'XEMI')]));
    Exit;
  end;
  if (s = 'CELL') and Assigned(ElementBySignature(e, 'XCIM')) then           // a cell's own imagespace
    Weather.Add(Format('{"sig":"CELL","id":"%s","form":"%s","XCIM":"%s"}', [EditorID(e), IntToHex(GetLoadOrderFormID(e), 8), GetElementEditValues(e, 'XCIM')]));
  if (s = 'WTHR') or (s = 'CLMT') or (s = 'REGN') or (s = 'SPGD') or (s = 'WATR') or (s = 'IMGS') or (s = 'IMAD') or (s = 'LIGH') then begin
    Dump(e, '');
    Weather.Add(Format('{"sig":"%s","id":"%s","form":"%s"%s}', [s, EditorID(e), IntToHex(GetLoadOrderFormID(e), 8), Buf]));
    Buf := '';
  end else if s = 'WRLD' then
  begin
    Dump(ElementBySignature(e, 'PNAM'), 'PNAM\');
    Weather.Add(Format('{"sig":"WRLD","id":"%s","climate":"%s","water":"%s","parent":"%s"%s}', [EditorID(e), EditorID(LinksTo(ElementBySignature(e, 'CNAM'))), EditorID(LinksTo(ElementBySignature(e, 'NAM2'))), EditorID(LinksTo(ElementBySignature(e, 'WNAM'))), Buf]));
    Buf := '';
  end;
  if s = 'CELL' then begin
    if (GetElementNativeValues(e, 'DATA') and 1) = 0 then Exit;          // interiors only
    Dump(ElementBySignature(e, 'XCLL'), '');
    Lines.Add(Format('{"kind":"cell","id":"%s","ltmp":"%s"%s}', [EditorID(e), EditorID(LinksTo(ElementBySignature(e, 'LTMP'))), Buf]));
  end else if s = 'LGTM' then begin
    Dump(ElementBySignature(e, 'DATA'), '');
    Lines.Add(Format('{"kind":"ltmp","id":"%s"%s}', [EditorID(e), Buf]));
  end else if s = 'WTHR' then begin
    Dump(ElementBySignature(e, 'NAM0'), 'NAM0\');
    Dump(ElementBySignature(e, 'FNAM'), 'FNAM\');
    Dump(ElementByName(e, 'Directional Ambient Lighting Colors'), 'DALC\');
    Lines.Add(Format('{"kind":"wthr","id":"%s"%s}', [EditorID(e), Buf]));
  end;
end;

function Finalize: integer;
begin
  Lines.SaveToFile(DataPath + '..\lighting.jsonl');
  Weather.SaveToFile(DataPath + '..\weather.jsonl');
  Log.Add(Format('%d weather lines', [Weather.Count]));
  Log.Add(Format('%d records', [Lines.Count]));
  Log.Add('DONE');
  Log.SaveToFile(DataPath + '..\lighting.log');
  Lines.Free; Log.Free; Weather.Free;
end;

end.
