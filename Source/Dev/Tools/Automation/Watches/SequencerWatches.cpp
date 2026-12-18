/**
 * @file SequencerWatches.cpp
 * @brief 시퀀서 재생기의 자동화 감시 값(기록 · 바인딩)입니다. 프레임 · 재생 속도 · 방향 · 입력 막기는 `SequencePlayerComponent` 의 `FUNCTION( Watch )` 다.
 * @details 개발 도구(DevTools)가 짓는 파일이라 배포 엔진에는 없다. 본문은 기능 형식의 공개 조회만 읽는다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Config/EngineConfig.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Input/Map/InputMap.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Presentation/IUILayerVisibility.h"
#include "Engine/Sequencer/SequencePlayerComponent.h"
#include "Engine/Sequencer/SequenceTimelineUtil.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct SequencePlayerComponentWatchesInternal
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
                const optional<SequenceHistoryKind> kind = tryParseEnum<SequenceHistoryKind>( query._key );
                if ( kind.has_value() )
                {
                    outValue.setNumber( static_cast<float64>( pPlayer->getHistory().countKind( *kind ) ) );
                    return true;
                }
                outValue.setText( "key must be Started, Finished, Stopped, Event, CameraSignal, UnboundBinding or Span" );
                return false;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( sequenceHistory, "Sequence.History", "Lines of one kind (key: Started, Finished, Stopped, Event, CameraSignal, UnboundBinding, Span) in the target's recent sequence history",
                               &SequencePlayerComponentWatchesInternal::tryGetHistory, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( sequenceBoundObject, "Sequence.BoundObject", "Name of the object the target's sequence player binds to binding id key; none when unbound",
                               &SequencePlayerComponentWatchesInternal::tryGetBoundObject, true, true, Simulation );
} // namespace sw
