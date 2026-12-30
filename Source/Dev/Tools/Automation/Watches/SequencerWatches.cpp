/**
 * @file SequencerWatches.cpp
 * @brief 시퀀서 재생기의 자동화 감시 값(기록 · 바인딩)입니다. 프레임 · 재생 속도 · 방향 · 입력 막기는 `SequencePlayerComponent` 의 `FUNCTION( Watch )` 다.
 * @details 개발 도구(DevTools)가 짓는 파일이라 배포 엔진에는 없다. 본문은 기능 형식의 공개 조회만 읽는다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/Gameplay/Sequencer/SequencePlaybackHistory.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Gameplay/Sequencer/SequencePlayerComponent.h"
#include "Engine/Gameplay/Sequencer/SequenceTimelineUtil.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/UI/Interface/IUILayerVisibility.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct SequencerWatchesInternal
        {
            /** @brief 감시 값 `Sequence.BoundObject` 입니다 — 바인딩 id key 가 묶인 오브젝트의 이름이고, 묶이지 않았으면 `none` 입니다. */
            [[nodiscard]] static bool tryGetBoundObject( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SequencePlayerComponent* pPlayer = query.findTargetComponent<SequencePlayerComponent>( outValue );
                if ( pPlayer == nullptr )
                    return false;
                int32 bindingID = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( query._key, 1, MathUtil::kMaxInt32, bindingID ) == false )
                {
                    outValue.setText( "key must be a binding id (1 or more)" );
                    return false;
                }
                const GameObject* pObject = pPlayer->findBoundObject( static_cast<uint32>( bindingID ) );
                outValue.setText( pObject != nullptr ? pObject->getName().c_str() : "none" );
                return true;
            }

            /** @brief 감시 값 `Sequence.History` 입니다 — 대상 플레이어의 기록에서 종류 key(`Event` · `CameraSignal` · `Finished` ...)의 줄 수입니다. */
            [[nodiscard]] static bool tryGetHistory( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SequencePlayerComponent* pPlayer = query.findTargetComponent<SequencePlayerComponent>( outValue );
                if ( pPlayer == nullptr )
                    return false;
                const optional<SequenceHistoryType> type = EnumNameCache::tryParseEnum<SequenceHistoryType>( query._key );
                if ( type.has_value() )
                {
                    outValue.setNumber( SequencePlaybackHistory::makeCopyOf( *pPlayer ).countOfType( *type ) );
                    return true;
                }
                outValue.setText( "key must be Started, Finished, Stopped, Event, CameraSignal, UnboundBinding or Span" );
                return false;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( sequenceHistory, "Sequence.History", "Lines of one type (key: Started, Finished, Stopped, Event, CameraSignal, UnboundBinding, Span) in the target's recent sequence history",
                               &SequencerWatchesInternal::tryGetHistory, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( sequenceBoundObject, "Sequence.BoundObject", "Name of the object the target's sequence player binds to binding id key; none when unbound",
                               &SequencerWatchesInternal::tryGetBoundObject, true, true, Simulation );
} // namespace sw
