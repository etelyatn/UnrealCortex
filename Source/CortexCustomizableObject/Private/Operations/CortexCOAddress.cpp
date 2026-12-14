#include "Operations/CortexCOAddress.h"

#include "EdGraph/EdGraph.h"
#include "CortexTypes.h"

namespace CortexCO
{
	namespace
	{
		FString PinBaseName(const UEdGraphPin* Pin)
		{
			return Pin != nullptr ? Pin->PinName.ToString() : FString();
		}
	}

	void BuildExposedPins(const UEdGraphNode* Node, TArray<FExposedPin>& OutPins)
	{
		OutPins.Reset();
		if (Node == nullptr)
		{
			return;
		}

		// Literal names are reserved so generated #k names never collide with an actual PinName.
		TSet<FString> LiteralNames;
		for (const UEdGraphPin* Pin : Node->Pins)
		{
			if (Pin != nullptr)
			{
				LiteralNames.Add(PinBaseName(Pin).ToLower());
			}
		}

		TSet<FString> EmittedNames;
		TSet<FString> SeenBaseNames;
		const FString NodeName = Node->GetName();

		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (Pin == nullptr)
			{
				continue;
			}

			const FString BaseName = PinBaseName(Pin);
			const FString LowerBase = BaseName.ToLower();
			FString Candidate;

			if (!SeenBaseNames.Contains(LowerBase))
			{
				Candidate = BaseName;
			}
			else
			{
				for (int32 Suffix = 1; ; ++Suffix)
				{
					const FString Trial = FString::Printf(TEXT("%s#%d"), *BaseName, Suffix);
					const FString LowerTrial = Trial.ToLower();
					if (!LiteralNames.Contains(LowerTrial) && !EmittedNames.Contains(LowerTrial))
					{
						Candidate = Trial;
						break;
					}
				}
			}

			SeenBaseNames.Add(LowerBase);
			EmittedNames.Add(Candidate.ToLower());

			FExposedPin Entry;
			Entry.Pin = Pin;
			Entry.Name = Candidate;
			Entry.Address = FString::Printf(TEXT("%s.%s"), *NodeName, *Candidate);
			OutPins.Add(MoveTemp(Entry));
		}
	}

	UEdGraphPin* FindPinByExposedName(
		UEdGraphNode* Node,
		const FString& ExposedName,
		FString& OutErrorCode,
		FString& OutError,
		TArray<FString>* OutAvailable)
	{
		if (Node == nullptr)
		{
			OutErrorCode = CortexErrorCodes::NodeNotFound;
			OutError = TEXT("Node is null");
			return nullptr;
		}

		TArray<FExposedPin> Pins;
		BuildExposedPins(Node, Pins);
		for (const FExposedPin& Entry : Pins)
		{
			if (Entry.Name == ExposedName)
			{
				return Entry.Pin;
			}
		}

		if (OutAvailable != nullptr)
		{
			for (const FExposedPin& Entry : Pins)
			{
				OutAvailable->Add(Entry.Name);
			}
		}
		OutErrorCode = CortexErrorCodes::PinNotFound;
		OutError = FString::Printf(TEXT("Pin '%s' was not found on node '%s'"), *ExposedName, *Node->GetName());
		return nullptr;
	}

	TArray<FString> FindNodeNameCandidates(UEdGraph* Graph, const FString& Query)
	{
		TArray<FString> Candidates;
		if (Graph == nullptr)
		{
			return Candidates;
		}

		for (const UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node != nullptr && Node->GetName().Contains(Query, ESearchCase::IgnoreCase))
			{
				Candidates.Add(Node->GetName());
				if (Candidates.Num() >= 50)
				{
					break;
				}
			}
		}
		return Candidates;
	}

	UEdGraphNode* FindNodeByName(
		UEdGraph* Graph,
		const FString& NodeName,
		FString& OutErrorCode,
		FString& OutError,
		TArray<FString>* OutCandidates)
	{
		if (Graph == nullptr)
		{
			OutErrorCode = CortexErrorCodes::GraphNotFound;
			OutError = TEXT("Graph is not available");
			return nullptr;
		}
		if (NodeName.IsEmpty())
		{
			OutErrorCode = CortexErrorCodes::InvalidField;
			OutError = TEXT("node must not be empty");
			return nullptr;
		}

		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node != nullptr && Node->GetName() == NodeName)
			{
				return Node;
			}
		}

		if (OutCandidates != nullptr)
		{
			*OutCandidates = FindNodeNameCandidates(Graph, NodeName);
		}
		OutErrorCode = CortexErrorCodes::NodeNotFound;
		OutError = FString::Printf(TEXT("Node '%s' was not found in the graph"), *NodeName);
		return nullptr;
	}

	bool ResolvePinAddress(
		UEdGraph* Graph,
		const FString& Address,
		FResolvedPin& OutResolved,
		FString& OutErrorCode,
		FString& OutError,
		TArray<FString>* OutAvailable)
	{
		FString NodeName;
		FString PinName;
		if (!Address.Split(TEXT("."), &NodeName, &PinName) || NodeName.IsEmpty() || PinName.IsEmpty())
		{
			OutErrorCode = CortexErrorCodes::InvalidField;
			OutError = FString::Printf(TEXT("Invalid pin address '%s'; expected NodeName.PinName[#k]"), *Address);
			return false;
		}

		UEdGraphNode* Node = FindNodeByName(Graph, NodeName, OutErrorCode, OutError);
		if (Node == nullptr)
		{
			return false;
		}

		UEdGraphPin* Pin = FindPinByExposedName(Node, PinName, OutErrorCode, OutError, OutAvailable);
		if (Pin == nullptr)
		{
			return false;
		}

		OutResolved.Node = Node;
		OutResolved.Pin = Pin;
		OutResolved.ExposedName = PinName;
		return true;
	}

	FString MakePinAddress(const UEdGraphNode* Node, const UEdGraphPin* Pin)
	{
		if (Node == nullptr || Pin == nullptr)
		{
			return FString();
		}

		TArray<FExposedPin> Pins;
		BuildExposedPins(Node, Pins);
		for (const FExposedPin& Entry : Pins)
		{
			if (Entry.Pin == Pin)
			{
				return Entry.Address;
			}
		}
		return FString();
	}
}
