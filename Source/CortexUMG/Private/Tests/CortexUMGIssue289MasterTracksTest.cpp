#include "Misc/AutomationTest.h"
#include "Tests/CortexUMGAnimationBindingTestUtils.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Channels/MovieSceneEventChannel.h"
#include "Components/Widget.h"
#include "MovieSceneSection.h"
#include "Sections/MovieSceneEventTriggerSection.h"
#include "Tracks/MovieSceneEventTrack.h"

namespace CortexUMGIssue289Test
{
    /** Adds one keyed event, bound to a UFunction of UWidget, to the fixture's master event track. */
    static bool AddKeyedEvent(
        FCortexUMGAnimationBindingFixture& Fixture, int32 Frame, const TCHAR* FunctionName)
    {
        for (UWidgetAnimation* Anim : Fixture.Blueprint->Animations)
        {
            if (!Anim || Anim->GetName() != TEXT("appearance") || !Anim->MovieScene)
            {
                continue;
            }
            for (UMovieSceneTrack* Track : Anim->MovieScene->GetTracks())
            {
                UMovieSceneEventTrack* EventTrack = Cast<UMovieSceneEventTrack>(Track);
                if (!EventTrack || EventTrack->GetAllSections().IsEmpty())
                {
                    continue;
                }
                UMovieSceneEventTriggerSection* Section = Cast<UMovieSceneEventTriggerSection>(EventTrack->GetAllSections()[0]);
                UFunction* Function = UWidget::StaticClass()->FindFunctionByName(FunctionName);
                if (!Section || !Function)
                {
                    return false;
                }
                FMovieSceneEvent Event;
                Event.Ptrs.Function = Function;
                Section->EventChannel.GetData().AddKey(FFrameNumber(Frame), Event);
                return true;
            }
        }
        return false;
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexUMGIssue289MasterTracksTest,
    "Cortex.UMG.Issue289.MasterTracks.EventTrack",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGIssue289MasterTracksTest::RunTest(const FString& Parameters)
{
    (void)Parameters;
    FCortexUMGAnimationBindingFixture Fixture(*this);
    TestTrue(TEXT("first event key added"), CortexUMGIssue289Test::AddKeyedEvent(Fixture, 24000, TEXT("ForceLayoutPrepass")));
    TestTrue(TEXT("second event key added"), CortexUMGIssue289Test::AddKeyedEvent(Fixture, 12000, TEXT("RemoveFromParent")));
    const TArray<uint8> Before = Fixture.CaptureAllAuthoredState();

    // Summary read: the event track is listed with class and counts, content stays opt-in.
    {
        const FCortexCommandResult Result = Fixture.Router.Execute(
            TEXT("umg.list_animation_bindings"), Fixture.InspectParams());
        if (!TestTrue(TEXT("summary inspection succeeds"), Result.bSuccess) || !Result.Data.IsValid())
        {
            return false;
        }
        const TArray<TSharedPtr<FJsonValue>>* MasterTracks = nullptr;
        if (!TestTrue(TEXT("master_tracks is reported"), Result.Data->TryGetArrayField(TEXT("master_tracks"), MasterTracks))
            || !TestEqual(TEXT("one master track"), MasterTracks->Num(), 1))
        {
            return false;
        }
        const TSharedPtr<FJsonObject> Track = (*MasterTracks)[0]->AsObject();
        TestTrue(TEXT("master track class is the event track"),
            Track->GetStringField(TEXT("track_class")).Contains(TEXT("MovieSceneEventTrack")));
        TestEqual(TEXT("one section"), Track->GetIntegerField(TEXT("section_count")), 1);
        TestEqual(TEXT("fixture custom-event key plus the two added"), Track->GetIntegerField(TEXT("key_count")), 3);
        TestFalse(TEXT("summary read omits key content"), Track->HasField(TEXT("sections")));
    }

    // Detailed read: sections, firing mode, and each key's time and endpoint.
    {
        TSharedPtr<FJsonObject> Params = Fixture.InspectParams();
        Params->SetBoolField(TEXT("include_track_content"), true);
        const FCortexCommandResult Result = Fixture.Router.Execute(TEXT("umg.list_animation_bindings"), Params);
        if (!TestTrue(TEXT("detailed inspection succeeds"), Result.bSuccess) || !Result.Data.IsValid())
        {
            return false;
        }
        const TArray<TSharedPtr<FJsonValue>>* MasterTracks = nullptr;
        if (!TestTrue(TEXT("master_tracks is reported"), Result.Data->TryGetArrayField(TEXT("master_tracks"), MasterTracks))
            || !TestEqual(TEXT("one master track"), MasterTracks->Num(), 1))
        {
            return false;
        }
        const TSharedPtr<FJsonObject> Track = (*MasterTracks)[0]->AsObject();
        TestTrue(TEXT("firing mode is reported"), Track->HasTypedField<EJson::Boolean>(TEXT("fire_events_when_forwards")));
        TestTrue(TEXT("firing position is reported"), Track->HasTypedField<EJson::String>(TEXT("event_position")));

        const TArray<TSharedPtr<FJsonValue>>* Sections = nullptr;
        if (!TestTrue(TEXT("sections are listed"), Track->TryGetArrayField(TEXT("sections"), Sections))
            || !TestEqual(TEXT("one section"), Sections->Num(), 1))
        {
            return false;
        }
        const TArray<TSharedPtr<FJsonValue>>* Keys = nullptr;
        if (!TestTrue(TEXT("keys are listed"), (*Sections)[0]->AsObject()->TryGetArrayField(TEXT("keys"), Keys))
            || !TestEqual(TEXT("three keys"), Keys->Num(), 3))
        {
            return false;
        }
        // Keys come back in time order. The first is the fixture's key bound to a Blueprint custom event.
        const TSharedPtr<FJsonObject> Custom = (*Keys)[0]->AsObject();
        TestEqual(TEXT("custom-event key frame"), Custom->GetIntegerField(TEXT("frame_number")), 360);
        TestEqual(TEXT("custom-event key endpoint"),
            Custom->GetStringField(TEXT("endpoint")), FString(TEXT("OnAuthoredAnimationEvent")));
        const TSharedPtr<FJsonObject> First = (*Keys)[1]->AsObject();
        TestEqual(TEXT("function key frame"), First->GetIntegerField(TEXT("frame_number")), 12000);
        TestEqual(TEXT("function key time at 24000 ticks/s"), First->GetNumberField(TEXT("time_seconds")), 0.5);
        TestEqual(TEXT("function key endpoint"), First->GetStringField(TEXT("endpoint")), FString(TEXT("RemoveFromParent")));
        const TSharedPtr<FJsonObject> Second = (*Keys)[2]->AsObject();
        TestEqual(TEXT("last key frame"), Second->GetIntegerField(TEXT("frame_number")), 24000);
        TestEqual(TEXT("last key endpoint"), Second->GetStringField(TEXT("endpoint")), FString(TEXT("ForceLayoutPrepass")));
    }

    // Master tracks repeat on every page, so their detail is read on the first page only: a later page of
    // a detailed read still lists them, with the summary and without the key content.
    {
        TSharedPtr<FJsonObject> First = Fixture.InspectParams();
        First->SetBoolField(TEXT("include_track_content"), true);
        First->SetNumberField(TEXT("limit"), 1);
        const FCortexCommandResult FirstPage = Fixture.Router.Execute(TEXT("umg.list_animation_bindings"), First);
        const TSharedPtr<FJsonObject>* Fingerprint = nullptr;
        if (TestTrue(TEXT("first page succeeds"), FirstPage.bSuccess) && FirstPage.Data.IsValid()
            && TestTrue(TEXT("first page carries the fingerprint"),
                FirstPage.Data->TryGetObjectField(TEXT("fingerprint"), Fingerprint)))
        {
            TSharedPtr<FJsonObject> Second = Fixture.InspectParams();
            Second->SetBoolField(TEXT("include_track_content"), true);
            Second->SetNumberField(TEXT("limit"), 1);
            Second->SetNumberField(TEXT("offset"), 1);
            Second->SetObjectField(TEXT("expected_fingerprint"), *Fingerprint);
            const FCortexCommandResult SecondPage = Fixture.Router.Execute(TEXT("umg.list_animation_bindings"), Second);
            const TArray<TSharedPtr<FJsonValue>>* MasterTracks = nullptr;
            if (TestTrue(TEXT("second page succeeds"), SecondPage.bSuccess) && SecondPage.Data.IsValid()
                && TestTrue(TEXT("second page still lists master tracks"),
                    SecondPage.Data->TryGetArrayField(TEXT("master_tracks"), MasterTracks))
                && TestEqual(TEXT("one master track on the second page"), MasterTracks->Num(), 1))
            {
                const TSharedPtr<FJsonObject> Track = (*MasterTracks)[0]->AsObject();
                TestEqual(TEXT("second page keeps the key count"), Track->GetIntegerField(TEXT("key_count")), 3);
                TestFalse(TEXT("second page omits key content"), Track->HasField(TEXT("sections")));
            }
        }
    }

    // An animation without master tracks reports an empty list, not a missing field.
    {
        TSharedPtr<FJsonObject> Params = Fixture.InspectParams();
        Params->SetStringField(TEXT("animation_name"), TEXT("idle"));
        const FCortexCommandResult Result = Fixture.Router.Execute(TEXT("umg.list_animation_bindings"), Params);
        if (TestTrue(TEXT("idle inspection succeeds"), Result.bSuccess) && Result.Data.IsValid())
        {
            const TArray<TSharedPtr<FJsonValue>>* MasterTracks = nullptr;
            TestTrue(TEXT("idle reports master_tracks"), Result.Data->TryGetArrayField(TEXT("master_tracks"), MasterTracks));
            if (MasterTracks)
            {
                TestEqual(TEXT("idle has no master tracks"), MasterTracks->Num(), 0);
            }
        }
    }

    TestTrue(TEXT("Reads do not change authored state"), Before == Fixture.CaptureAllAuthoredState());
    return true;
}
