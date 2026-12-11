/**
 * @file SRPGCursorComponentDebugSections.cpp
 * @brief `SRPGCursorComponent` 의 디버그 HUD 섹션(`tacticsgrowth` — 성장 디버거)과 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/Console/GameplayDebugTarget.h"
#include "Dev/Features/TacticsSRPG/Client/GrowthLogDebugLines.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Input/Map/GameInputView.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Client/SRPGCursorComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Component/SRPGGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct SRPGCursorComponentDebugSectionsInternal
        {
            static constexpr int32 kGrowthSectionOrder = 290; ///< 디버그 HUD 구역의 정렬 순서이다

            /** @brief 디렉터 전장 유닛의 지금 레벨 · 경험치와 최근 성장 기록을 씁니다. 디렉터가 없으면 그 줄 하나입니다. */
            static void writeGrowth( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* const   pManager = GameplayDebugTarget::findActiveObjectManager();
                const SRPGCursorComponent* const pCursor  = pManager != nullptr ? GameplayDebugTarget::findTargetOrLowestIDComponent<SRPGCursorComponent>( writer.getSceneIterationKey(), *pManager ) : nullptr;
                if ( pCursor == nullptr )
                {
                    writer.addLine( "target", "none (no SRPG cursor in the active scene)" );
                    return;
                }
                const SRPGGameModeComponent* const pDirector = static_cast<const SRPGGameModeComponent*>( pCursor->findGameMode( *pManager ) );
                if ( pDirector == nullptr )
                {
                    writer.addLine( "target", "none (the cursor has no SRPG game mode)" );
                    return;
                }
                const SRPGCatalog* const pCatalog = pDirector->findCatalog();
                const vector<SRPGUnit>&  listUnit = pDirector->getField().getUnits();
                for ( size_t unitIndex = 0; unitIndex < listUnit.size(); ++unitIndex )
                {
                    const SRPGUnit&                          unit = listUnit[unitIndex];
                    StringBuilder<constant::buffer::kMax256> value;
                    value.append( unit._pDef != nullptr ? unit._pDef->_id.c_str() : "?" );
                    value.append( unit._bAlive == SW_TRUE ? "" : " (down)" );
                    value.appendFormat( " pilot Lv %# xp %#", unit._pilotLevel.getLevel(), unit._pilotLevel.getXP() );
                    if ( pCatalog != nullptr )
                        value.appendFormat( "/%#", pCatalog->getPilotCurve().getXPToNext( unit._pilotLevel.getLevel() ) );
                    value.appendFormat( ", unit Lv %# xp %#", unit._unitLevel.getLevel(), unit._unitLevel.getXP() );
                    if ( pCatalog != nullptr )
                        value.appendFormat( "/%#", pCatalog->getUnitCurve().getXPToNext( unit._unitLevel.getLevel() ) );
                    fixed_string<constant::buffer::kMax32> label;
                    label.assignFormat( "unit %#", unitIndex );
                    writer.addLine( label.view(), value.view() );
                }
                const uint32 used = static_cast<uint32>( listUnit.size() );
                GrowthLogDebugLines::write( writer, pDirector->getGrowthLog(), GameplayDebugTarget::kMaxLines > used ? GameplayDebugTarget::kMaxLines - used : 0u );
            }
        };
    } // namespace

    SW_AUTOMATION_GETTER_WATCH( srpgCursorX, "SRPG.CursorX", "Cursor cell X", SRPGCursorComponent, &SRPGCursorComponent::getCursorX, Simulation );
    SW_AUTOMATION_GETTER_WATCH( srpgCursorY, "SRPG.CursorY", "Cursor cell Y", SRPGCursorComponent, &SRPGCursorComponent::getCursorY, Simulation );
    SW_DEBUG_HUD_SECTION( tacticsGrowth, "tacticsgrowth", "Tactics growth (levels, xp, sources)", SRPGCursorComponentDebugSectionsInternal::kGrowthSectionOrder, DebugHUDSectionFlag::kNone, &SRPGCursorComponentDebugSectionsInternal::writeGrowth );
} // namespace sw
