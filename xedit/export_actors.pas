(*
  SSEEdit script: every placed actor (ACHR) and every NPC_, LVLN, RACE, ARMO, ARMA, OTFT, LVLI, GLOB record
  (winning overrides) -> <lab>\actors.jsonl. DumpRefs -Actors checks GameFiles' readings against it.
  All FormIDs are load-order FormIDs. One line per record:
    {"sig":"ACHR","id","base","cell","pos":[..],"rot":[..],"scale","flags"(record header),"dead"}
    {"sig":"NPC_","id","edid","file","race","skin","outfit","tpl","acbs"(flags, hex),"tflags"(hex),"height","weight"}
    {"sig":"RACE","id","edid","skin","arace"(armor race),"mh","fh"}          male / female height
    {"sig":"ARMO","id","edid","slots","arma":[ids]}
    {"sig":"ARMA","id","edid","race","races":[ids],"m","f","slots","wm","wf"(weight slider)}
    {"sig":"GLOB","id","edid","value"}
    {"sig":"OTFT","id","edid","items":[ids]}
    {"sig":"LVLN"/"LVLI","id","edid","chance","flags","global","e":[[level,id,count],..]}
  Run (with the author's local runner, not in this repo): run_xedit.ps1 -Script export_actors.pas -DoneLog <lab>\actors.log -Lab <lab> -XEdit <xEdit folder>
*)
unit ExportActors;

var
  Lines, Log: TStringList;

function LoId(e: IInterface): string;
begin
  Result := '';
  if Assigned(e) then Result := IntToHex(GetLoadOrderFormID(e), 8);
end;

function Esc(s: string): string;
begin
  Result := StringReplace(StringReplace(s, '\', '/', [rfReplaceAll]), '"', '''', [rfReplaceAll]);
end;

function LinkOf(e: IInterface; sig: string): IInterface;   // the record a FormID subrecord points to, winning version
begin
  Result := LinksTo(ElementBySignature(e, sig));
  if Assigned(Result) then Result := WinningOverride(Result);
end;

function Slots(e: IInterface): string;
var
  b: IInterface;
begin
  b := ElementBySignature(e, 'BOD2');
  if not Assigned(b) then b := ElementBySignature(e, 'BODT');
  Result := '';
  if Assigned(b) then Result := IntToHex(GetNativeValue(ElementByIndex(b, 0)), 8);
end;

procedure AddRec(r: IInterface);
var
  sig, s, e: string;
  l, x, t: IInterface;
  i: integer;
begin
  sig := Signature(r);
  if sig = 'NPC_' then begin
    Lines.Add(Format('{"sig":"NPC_","id":"%s","edid":"%s","file":"%s","race":"%s","skin":"%s","outfit":"%s","tpl":"%s","acbs":"%s","tflags":"%s","height":"%s","weight":"%s"}', [
      LoId(r), EditorID(r), GetFileName(GetFile(MasterOrSelf(r))), LoId(LinkOf(r, 'RNAM')), LoId(LinkOf(r, 'WNAM')), LoId(LinkOf(r, 'DOFT')), LoId(LinkOf(r, 'TPLT')),
      IntToHex(GetElementNativeValues(r, 'ACBS\Flags'), 8), IntToHex(GetElementNativeValues(r, 'ACBS\Template Flags'), 8),
      GetElementEditValues(r, 'NAM6'), GetElementEditValues(r, 'NAM7')]));
  end
  else if sig = 'RACE' then begin
    Lines.Add(Format('{"sig":"RACE","id":"%s","edid":"%s","skin":"%s","arace":"%s","mh":"%s","fh":"%s"}', [
      LoId(r), EditorID(r), LoId(LinkOf(r, 'WNAM')), LoId(LinkOf(r, 'RNAM')), GetElementEditValues(r, 'DATA\Male Height'), GetElementEditValues(r, 'DATA\Female Height')]));
  end
  else if sig = 'ARMO' then begin
    l := ElementByName(r, 'Armature');
    s := '';
    for i := 0 to ElementCount(l) - 1 do begin
      t := LinksTo(ElementByIndex(l, i));
      if not Assigned(t) then Continue;
      t := WinningOverride(t);
      if s <> '' then s := s + ',';
      s := s + '"' + LoId(t) + '"';
    end;
    Lines.Add(Format('{"sig":"ARMO","id":"%s","edid":"%s","slots":"%s","arma":[%s]}', [LoId(r), EditorID(r), Slots(r), s]));
  end
  else if sig = 'ARMA' then begin
    l := ElementByName(r, 'Additional Races');
    s := '';
    for i := 0 to ElementCount(l) - 1 do begin
      if s <> '' then s := s + ',';
      s := s + '"' + LoId(WinningOverride(LinksTo(ElementByIndex(l, i)))) + '"';
    end;
    Lines.Add(Format('{"sig":"ARMA","id":"%s","edid":"%s","race":"%s","races":[%s],"m":"%s","f":"%s","slots":"%s","wm":"%s","wf":"%s"}', [
      LoId(r), EditorID(r), LoId(LinkOf(r, 'RNAM')), s, Esc(GetElementEditValues(r, 'Male Biped Model\MOD2')),
      Esc(GetElementEditValues(r, 'Female Biped Model\MOD3')), Slots(r),
      GetElementEditValues(r, 'DNAM\Weight slider - Male'), GetElementEditValues(r, 'DNAM\Weight slider - Female')]));
  end
  else if sig = 'OTFT' then begin
    l := ElementBySignature(r, 'INAM');
    s := '';
    for i := 0 to ElementCount(l) - 1 do begin
      t := LinksTo(ElementByIndex(l, i));
      if not Assigned(t) then Continue;
      t := WinningOverride(t);
      if s <> '' then s := s + ',';
      s := s + '"' + LoId(t) + '"';
    end;
    Lines.Add(Format('{"sig":"OTFT","id":"%s","edid":"%s","items":[%s]}', [LoId(r), EditorID(r), s]));
  end
  else if sig = 'GLOB' then
    Lines.Add(Format('{"sig":"GLOB","id":"%s","edid":"%s","value":"%s"}', [LoId(r), EditorID(r), GetElementEditValues(r, 'FLTV')]))
  else if (sig = 'LVLN') or (sig = 'LVLI') then begin
    l := ElementByName(r, 'Leveled List Entries');
    s := '';
    for i := 0 to ElementCount(l) - 1 do begin
      x := ElementByIndex(l, i);
      t := LinksTo(ElementByPath(x, 'LVLO\Reference'));
      if Assigned(t) then t := WinningOverride(t);
      if s <> '' then s := s + ',';
      s := s + Format('[%s,"%s",%s]', [GetElementEditValues(x, 'LVLO\Level'), LoId(t), GetElementEditValues(x, 'LVLO\Count')]);
    end;
    e := GetElementEditValues(r, 'LVLD');
    if e = '' then e := '0';
    Lines.Add(Format('{"sig":"%s","id":"%s","edid":"%s","chance":%s,"flags":%s,"global":"%s","e":[%s]}', [
      sig, LoId(r), EditorID(r), e, IntToStr(GetElementNativeValues(r, 'LVLF')), LoId(LinkOf(r, 'LVLG')), s]));
  end;
end;

function Initialize: integer;
begin
  Lines := TStringList.Create;
  Log := TStringList.Create;
end;

function Process(e: IInterface): integer;
begin
  if not IsWinningOverride(e) then Exit;
  if Signature(e) <> 'ACHR' then begin
    AddRec(e);
    Exit;
  end;
  Lines.Add(Format('{"sig":"ACHR","id":"%s","base":"%s","cell":"%s","pos":[%s,%s,%s],"rot":[%s,%s,%s],"scale":"%s","flags":%s,"dead":%s}', [
    LoId(e), LoId(WinningOverride(BaseRecord(e))), LoId(LinksTo(ElementByName(e, 'Cell'))),
    GetElementEditValues(e, 'DATA\Position\X'), GetElementEditValues(e, 'DATA\Position\Y'), GetElementEditValues(e, 'DATA\Position\Z'),
    GetElementEditValues(e, 'DATA\Rotation\X'), GetElementEditValues(e, 'DATA\Rotation\Y'), GetElementEditValues(e, 'DATA\Rotation\Z'),
    GetElementEditValues(e, 'XSCL'), IntToStr(GetElementNativeValues(e, 'Record Header\Record Flags')),
    GetElementEditValues(e, 'Record Header\Record Flags\Starts Dead')]));
end;

function Finalize: integer;
begin
  Lines.SaveToFile(DataPath + '..\actors.jsonl');
  Log.Add(Format('Wrote %d lines', [Lines.Count]));
  Log.Add('DONE');
  Log.SaveToFile(DataPath + '..\actors.log');
  Lines.Free; Log.Free;
end;

end.
