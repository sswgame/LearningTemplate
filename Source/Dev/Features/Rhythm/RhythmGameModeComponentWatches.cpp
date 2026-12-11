/**
 * @file RhythmGameModeComponentWatches.cpp
 * @brief `RhythmGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Casual/Rhythm/Component/RhythmGameModeComponent.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( rhythmState, "Rhythm.State", "MatchResult name of the song", RhythmGameModeComponent, &RhythmGameModeComponent::getState, Simulation );
    SW_AUTOMATION_GETTER_WATCH( rhythmMusicTime, "Rhythm.MusicTime", "Music time the song is judged at (s)", RhythmGameModeComponent, &RhythmGameModeComponent::getMusicTime, Simulation );
    SW_AUTOMATION_GETTER_WATCH( rhythmJudged, "Rhythm.Judged", "Judgments so far (long notes count twice)", RhythmGameModeComponent, &RhythmGameModeComponent::getJudged, Simulation );
    SW_AUTOMATION_GETTER_WATCH( rhythmMissed, "Rhythm.Missed", "Missed judgments", RhythmGameModeComponent, &RhythmGameModeComponent::getMissed, Simulation );
    SW_AUTOMATION_GETTER_WATCH( rhythmMaxCombo, "Rhythm.MaxCombo", "Longest combo", RhythmGameModeComponent, &RhythmGameModeComponent::getMaxCombo, Simulation );
    SW_AUTOMATION_GETTER_WATCH( rhythmScore, "Rhythm.Score", "Score", RhythmGameModeComponent, &RhythmGameModeComponent::getScore, Simulation );
} // namespace sw
