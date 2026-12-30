/**
 * @file AIDebugSections.cpp
 * @brief 런타임 NPC 디버거(HUD 섹션 `npc`)입니다 — 일정(왜 지금 이 일인가) · 판단 상태 · 행동 트리의 머문 잎 · 블랙보드를 한 흐름으로 읽는다.
 * @details 일정 창(`ScheduleDebugPanel`)과 행동 트리 창(`BehaviorTreePanel`)은 따로 있고 그대로 둔다 — 이 섹션은 한 개체를 고르면 둘의 근거를 잇는다.
 *          일정 NPC 는 `debug.target` 의 이름과 같은 id 의 NPC(없으면 첫 일정의 첫 NPC), AI 는 같은 대상의 `AIControllerComponent`(없으면 첫 것)다.
 *          스케줄 없는 AI 도 같은 섹션이 아래 절을 보인다(일정 절만 비어 있다). 읽기만 하고, 꺼져 있으면 불리지 않는다.
 */
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Dev/Game/Character/AI/Schedule/ScheduleDebugText.h"
#include "Dev/Tools/Automation/Interface/AutomationComponentWatch.h"
#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Console/Interface/DebugHUDSectionWriter.inl"
#include "Dev/Tools/Console/Interface/GameplayDebugTarget.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/NPCScheduleComponent.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleSimulation.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAIDebugSectionField{};
        template <>
        constexpr PrivateField<&AIControllerComponent::_moveStatus> kAIDebugSectionField<struct MoveStatus>{};

        struct AIDebugSectionsInternal
        {
            /** @brief 일정 절 — 대상 오브젝트의 NPC(`NPCScheduleComponent` 의 id), 없으면 첫 일정의 첫 NPC 의 설명 글(`ScheduleDebugText::describeNPC`)을 줄마다 적는다. 적은 줄 수를 돌려준다. */
            static uint32 writeSchedule( DebugHUDSectionWriter& writer, uint32 maxLines )
            {
                vector<const ScheduleSimulation*> listSystem;
                ScheduleSimulation::collectLiveSystems( listSystem );
                const ScheduleSimulation*      pFound   = nullptr;
                int32                          npcIndex = constant::InvalidIndex::kInt32;
                const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                const GameObject* const        pTarget  = pManager != nullptr ? GameplayDebugTarget::findTargetObject( *pManager ) : nullptr;
                for ( const ScheduleSimulation* pSystem : listSystem )
                {
                    if ( pSystem == nullptr || pSystem->getNPCCount() == 0 )
                        continue;
                    const optional<int32> namedIndex = pTarget != nullptr ? NPCScheduleComponent::findNPCIndex( *pSystem, *pTarget ) : optional<int32>{};
                    if ( namedIndex.has_value() )
                    {
                        pFound   = pSystem;
                        npcIndex = *namedIndex;
                        break;
                    }
                    if ( pFound == nullptr )
                    {
                        pFound   = pSystem;
                        npcIndex = 0;
                    }
                }
                if ( pFound == nullptr )
                {
                    writer.addLine( "schedule", "none (no live schedule)" );
                    return 1;
                }
                writer.addLine( "schedule npc", string_view{ pFound->getNPCID( npcIndex ).c_str() } );
                string explanation;
                ScheduleDebugText::describeNPC( *pFound, npcIndex, explanation );
                uint32 lineCount = 1;
                StringUtil::forEachLine( explanation, [&]( string_view line )
                {
                    if ( line.empty() || lineCount >= maxLines )
                        return;
                    writer.addLine( "why", line );
                    ++lineCount;
                } );
                return lineCount;
            }

            /** @brief AI 절 — 판단 상태 · 이동 · 행동 트리의 머문 잎 · 블랙보드 칸(이름순). */
            static void writeController( DebugHUDSectionWriter& writer, uint32 maxLines )
            {
                const AIControllerComponent* const pController = GameplayDebugTarget::findInActiveScene<AIControllerComponent>( writer.getSceneIterationKey() );
                if ( pController == nullptr )
                {
                    writer.addLine( "ai", "none (no AI controller in the active scene)" );
                    return;
                }
                writer.addLine( "ai target", string_view{ pController->getOwnerName().c_str() } );
                writer.addLine( "state", pController->getStateName().empty() == false ? string_view{ pController->getStateName().c_str() } : string_view( "-" ) );
                writer.addLine( "move", string_view{ EnumNameCache::getEnumName( kAIDebugSectionField<MoveStatus>.read( *pController ) ) } );
                if ( const BehaviorTreeRunner* pRunner = pController->getBehaviorTreeRunner() )
                {
                    const utf8* pLeaf = pRunner->getActiveLeafName();
                    writer.addLine( "bt leaf", pLeaf != nullptr && pLeaf[0] != '\0' ? string_view{ pLeaf } : string_view( "-" ) );
                }
                else
                {
                    writer.addLine( "bt leaf", "no behavior tree runner" );
                }
                vector<hashed_string> listKey;
                pController->getBlackboard().collectKeys( listKey );
                uint32 lineCount = 0;
                for ( const hashed_string& key : listKey )
                {
                    if ( ++lineCount > maxLines )
                    {
                        writer.addLineFormat( "...", "%# keys", static_cast<uint64>( listKey.size() ) );
                        break;
                    }
                    const Blackboard::Value* pValue = pController->getBlackboard().findValue( key );
                    // 값이 없으면 종류 None 인 빈 값이 "-" 로 서식된다.
                    const fixed_string<constant::buffer::kMax128> text = ( pValue != nullptr ? *pValue : Blackboard::Value{} ).formatText();
                    fixed_string<constant::buffer::kMax128>       label;
                    formatstring( label, "bb %#", key.c_str() );
                    writer.addLine( label.view(), text.view() );
                }
            }

            static void writeNPC( DebugHUDSectionWriter& writer )
            {
                const uint32 scheduleLines = writeSchedule( writer, GameplayDebugTarget::kMaxLines / 2 );
                writeController( writer, GameplayDebugTarget::kMaxLines - scheduleLines );
            }
        };
    } // namespace

    SW_DEBUG_HUD_SECTION( npc, AIControllerComponent::kDebugCategoryName, "NPC (schedule, AI, blackboard)", 230, DebugHUDSectionFlag::None, &AIDebugSectionsInternal::writeNPC );
} // namespace sw
