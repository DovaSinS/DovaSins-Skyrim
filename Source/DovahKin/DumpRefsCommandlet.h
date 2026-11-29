// Step-1 check, run without a window (check output goes to the <lab>\v5\ folder):
//   UnrealEditor-Cmd.exe DovahKin.uproject -run=DumpRefs -Lab="<lab>"        placed objects -> <lab>\v5\refs_ext.jsonl, refs_int.jsonl
//   ... -run=DumpRefs -Lab="<lab>" -Models="<Data>"   every placed model read from the archives -> <lab>\v5\models.txt
//   UnrealEditor-Cmd.exe DovahKin.uproject -run=DumpRefs -Bsa="<Data>" -Out="<folder>" [-Every=N] [-All]   archives: list + every Nth file (-All: unpack the rest too, unsaved)
#pragma once
#include "Commandlets/Commandlet.h"
#include "DumpRefsCommandlet.generated.h"

UCLASS()
class UDumpRefsCommandlet : public UCommandlet
{
	GENERATED_BODY()
public:
	virtual int32 Main(const FString& Params) override;
};
