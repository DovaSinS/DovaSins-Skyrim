(*
  SSEEdit script: every exterior Tamriel cell -> its hold, to <lab>\regions.jsonl {"x","y","loc","hold"}.
  Hold = the cell's location (XLCN) followed up its Parent Location (PNAM) chain to the first location whose
  EditorID ends in "HoldLocation" (e.g. WhiterunHoldLocation). Cells with no location get hold "".
  Run (with the author's local runner, not in this repo): run_xedit.ps1 -Script export_regions.pas -DoneLog <lab>\regions.log
*)
unit ExportRegions;

var
  Lines, Log: TStringList;

function Initialize: integer;
begin
  Lines := TStringList.Create;
  Log := TStringList.Create;
end;

function HoldOf(loc: IInterface): string;
var
  i: integer;
begin
  Result := '';
  for i := 0 to 10 do begin
    if not Assigned(loc) then Exit;
    if Pos('HoldLocation', EditorID(loc)) > 0 then begin
      Result := EditorID(loc);
      Exit;
    end;
    loc := LinksTo(ElementBySignature(loc, 'PNAM'));
  end;
end;

function Process(e: IInterface): integer;
var
  loc: IInterface;
begin
  if Signature(e) <> 'CELL' then Exit;
  if not IsWinningOverride(e) then Exit;
  if EditorID(LinksTo(ElementByName(e, 'Worldspace'))) <> 'Tamriel' then Exit;
  if not Assigned(ElementByPath(e, 'XCLC')) then Exit;
  loc := LinksTo(ElementBySignature(e, 'XLCN'));
  Lines.Add(Format('{"x":%d,"y":%d,"loc":"%s","hold":"%s"}', [
    Integer(GetElementNativeValues(e, 'XCLC\X')), Integer(GetElementNativeValues(e, 'XCLC\Y')), EditorID(loc), HoldOf(loc)]));
end;

function Finalize: integer;
begin
  Lines.SaveToFile(DataPath + '..\regions.jsonl');
  Log.Add(Format('Wrote %d cells', [Lines.Count]));
  Log.Add('DONE');  // the local runner waits for this line
  Log.SaveToFile(DataPath + '..\regions.log');
  Lines.Free;
  Log.Free;
end;

end.
