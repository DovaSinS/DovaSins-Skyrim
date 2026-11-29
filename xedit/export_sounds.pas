(*
  SSEEdit script: check data. Every winning SOUN (sound marker), SNDR (sound descriptor), SNCT (sound category),
  SOPM (output model) and the footstep chain (FSTS footstep sets, FSTP footsteps, IPDS impact data sets, IPCT impacts,
  MATT materials, LTEX ground textures; ARMA: only its SNDD footstep set) to <lab>\sounds.jsonl, one line per record, every field flat ("path":"value"):
    {"kind":"SNDR","id":<FormID as xEdit shows it>,"edid":<EDID>, ...every field of the record}
  Array items get "#<index>" after their name. Field names are xEdit's own, so nothing is guessed here.
  Run (with the author's local runner, not in this repo): run_xedit.ps1 -Script export_sounds.pas -DoneLog <lab>\sounds.log (used by ue5 DumpRefs -Sounds)
*)
unit ExportSounds;

var
  Lines, Log: TStringList;
  Buf: string;

function Esc(s: string): string;
begin
  Result := StringReplace(StringReplace(s, '\', '\\', [rfReplaceAll]), '"', '\"', [rfReplaceAll]);
end;

procedure Dump(el: IInterface; prefix: string);
var
  i, t: integer;
  c: IInterface;
  n: string;
begin
  if not Assigned(el) then Exit;
  t := ElementType(el);
  for i := 0 to ElementCount(el) - 1 do begin
    c := ElementByIndex(el, i);
    n := prefix + Name(c);
    if (t = etSubRecordArray) or (t = etArray) then n := n + '#' + IntToStr(i);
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
  s: string;
begin
  if not IsWinningOverride(e) then Exit;
  s := Signature(e);
  Buf := '';
  if s = 'REFR' then begin                                               // placed sound markers: every field of the ref
    if Signature(BaseRecord(e)) <> 'SOUN' then Exit;
    Dump(e, '');
    Lines.Add(Format('{"kind":"REFR","id":"%s","edid":"%s"%s}', [IntToHex(GetLoadOrderFormID(e), 8), Esc(EditorID(BaseRecord(e))), Buf]));
    Exit;
  end;
  if s = 'ARMA' then begin                                               // armour addons: only their footstep set
    if not Assigned(ElementBySignature(e, 'SNDD')) then Exit;
    Lines.Add(Format('{"kind":"ARMA","id":"%s","edid":"%s","value":"%s"}', [IntToHex(GetLoadOrderFormID(e), 8), Esc(EditorID(e)), Esc(GetEditValue(ElementBySignature(e, 'SNDD')))]));
    Exit;
  end;
  if (s <> 'SOUN') and (s <> 'SNDR') and (s <> 'SNCT') and (s <> 'SOPM') and (s <> 'FSTS') and (s <> 'FSTP') and (s <> 'IPDS') and (s <> 'IPCT') and (s <> 'MATT') and (s <> 'LTEX') then begin
    if not Assigned(ElementBySignature(e, 'SNAM')) or (s = 'CELL') or (s = 'WRLD') then Exit;   // other records with a sound (SNAM): what xEdit calls it
    Lines.Add(Format('{"kind":"SNAM","sig":"%s","id":"%s","edid":"%s","name":"%s","value":"%s"}', [s, IntToHex(GetLoadOrderFormID(e), 8), Esc(EditorID(e)),
      Esc(Name(ElementBySignature(e, 'SNAM'))), Esc(GetEditValue(ElementBySignature(e, 'SNAM')))]));
    Exit;
  end;
  Dump(e, '');
  Lines.Add(Format('{"kind":"%s","id":"%s","edid":"%s"%s}', [s, IntToHex(GetLoadOrderFormID(e), 8), Esc(EditorID(e)), Buf]));
end;

function Finalize: integer;
begin
  Lines.SaveToFile(DataPath + '..\sounds.jsonl');
  Log.Add(Format('%d records', [Lines.Count]));
  Log.Add('DONE');
  Log.SaveToFile(DataPath + '..\sounds.log');
  Lines.Free; Log.Free;
end;

end.
