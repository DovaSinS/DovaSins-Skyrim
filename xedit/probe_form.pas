(*
  SSEEdit script: dump every override of the record(s) whose FormID is in <lab>\probe_forms.txt
  (one hex FormID per line) to <lab>\probe_form.log: signature, file, worldspace, cell, base, model,
  position, flags. Diagnostic for "the game shows it, our export does not".
*)
unit ProbeForm;

var
  Want, Log: TStringList;

function Initialize: integer;
begin
  Want := TStringList.Create;
  Want.LoadFromFile(DataPath + '..\probe_forms.txt');
  Log := TStringList.Create;
end;

function Process(e: IInterface): integer;
var
  cell, base: IInterface;
begin
  if Want.IndexOf(IntToHex(FormID(e), 8)) < 0 then Exit;
  cell := LinksTo(ElementByName(e, 'Cell'));
  base := LinksTo(ElementByPath(e, 'NAME'));
  Log.Add(Format('%s %s file=%s winning=%d ws=%s cell=%s persistent=%d deleted=%d disabled=%d', [
    IntToHex(FormID(e), 8), Signature(e), GetFileName(GetFile(e)), Integer(IsWinningOverride(e)),
    EditorID(LinksTo(ElementByName(cell, 'Worldspace'))), Name(cell), Integer(GetIsPersistent(e)),
    Integer(GetIsDeleted(e)), Integer(GetIsInitiallyDisabled(e))]));
  Log.Add('   self=' + Name(e) + ' selfmodel=' + GetElementEditValues(e, 'Model\MODL'));
  Log.Add('   base=' + Name(base) + ' model=' + GetElementEditValues(base, 'Model\MODL'));
  Log.Add('   pos=' + GetElementEditValues(e, 'DATA\Position\X') + ',' + GetElementEditValues(e, 'DATA\Position\Y') + ',' +
          GetElementEditValues(e, 'DATA\Position\Z') + ' rot=' + GetElementEditValues(e, 'DATA\Rotation\Z') +
          ' parent=' + GetElementEditValues(e, 'XESP\Reference'));
end;

function Finalize: integer;
begin
  Log.Add('DONE');  // the local runner waits for this line
  Log.SaveToFile(DataPath + '..\probe_form.log');
  Want.Free; Log.Free;
end;

end.
