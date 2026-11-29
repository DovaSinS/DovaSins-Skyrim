(*
  SSEEdit script: make a tiny TEST plugin that overrides chosen fields, for real-game measures (e.g. one IMGS field per test).
  Reads xEdit's Edit Scripts\make_test_plugin.txt:
    line 1: out=<full path of the .esp to write>
    then one edit per line, tab separated: <signature> <editor id> <element path> <value>
      e.g. IMGS<TAB>ISSkyrimClearDAY<TAB>HNAM - HDR\Eye Adapt Speed<TAB>5.0
  Each record is copied as an override from its winning version, the field set, the plugin written with FileWriteToStream
  (nothing saved into the data folder). Log: Edit Scripts\make_test_plugin.log (ends DONE, for the local runner).
  Never play a save made with the plugin on; take it out of Plugins.txt after the test.
*)
unit MakeTestPlugin;

var
  Edits, Log: TStringList;
  OutPath: string;
  Plugin: IInterface;

function Initialize: integer;
var
  i: integer;
begin
  Edits := TStringList.Create;
  Edits.LoadFromFile(wbScriptsPath + 'make_test_plugin.txt');
  Log := TStringList.Create;
  OutPath := Copy(Edits[0], 5, 1000);
  Edits.Delete(0);
  for i := Edits.Count - 1 downto 0 do if Trim(Edits[i]) = '' then Edits.Delete(i);
end;

function Process(e: IInterface): integer;
var
  i: integer;
  f: TStringList;
  o: IInterface;
begin
  if not IsWinningOverride(e) then Exit;
  f := TStringList.Create;
  f.Delimiter := #9; f.StrictDelimiter := True;
  for i := 0 to Edits.Count - 1 do begin
    f.DelimitedText := Edits[i];
    if (Signature(e) = f[0]) and SameText(EditorID(e), f[1]) then begin
      if not Assigned(Plugin) then Plugin := AddNewFileName(ExtractFileName(OutPath));
      AddMasterIfMissing(Plugin, GetFileName(GetFile(MasterOrSelf(e))));
      o := wbCopyElementToFile(e, Plugin, False, True);
      Log.Add(Format('%s %s %s: %s -> %s (from %s)', [f[0], f[1], f[2], GetElementEditValues(o, f[2]), f[3], GetFileName(GetFile(e))]));
      SetElementEditValues(o, f[2], f[3]);
      Log.Add('   now ' + GetElementEditValues(o, f[2]));
    end;
  end;
  f.Free;
end;

function Finalize: integer;
var
  fs: TFileStream;
begin
  if Assigned(Plugin) then begin
    fs := TFileStream.Create(OutPath, fmCreate);
    try FileWriteToStream(Plugin, fs, False); finally fs.Free; end;
    Log.Add('wrote ' + OutPath);
  end else Log.Add('no record matched, nothing written');
  Log.Add('DONE');  // the local runner waits for this line
  Log.SaveToFile(wbScriptsPath + 'make_test_plugin.log');
  Edits.Free; Log.Free;
end;

end.
