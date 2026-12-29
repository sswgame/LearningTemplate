/**
 * @file SRPGCursorComponentDebugSections.cpp
 * @brief `SRPGCursorComponent` 의 디버그 HUD 섹션(`tacticsgrowth` — 성장 디버거)입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/System/Console/GameplayDebugTarget.h"
#include "Dev/Features/TacticsSRPG/Client/GrowthLogDebugLines.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Client/SRPGCursorComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Component/SRPGGameModeComponent.h"

#include "Foundation/Reflection/HasStaticType.h"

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
                const GameObjectManager* const   pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                const SRPGCursorComponent* const pCursor  = pManager != nullptr ? GameplayDebugTarget::findTargetOrLowestIDComponent<SRPGCursorComponent>( writer.getSceneIterationKey(), *pManager ) : nullptr;
                if ( pCursor == nullptr )
                {
                    writer.addLine( "target", "none (no SRPG cursor in the active scene)" );
                    return;
                }
                // 커서가 찾는 디렉터는 기반 형식이다 — 다른 게임 모드가 서 있으면 형식으로 거른다.
                const SRPGGameModeComponent* const pDirector = TypeCastUtil::castTo<SRPGGameModeComponent>( pCursor->findGameMode( *pManager ) );
                if ( pDirector == nullptr )
                {
                    writer.addLine( "target", "none (the cursor has no SRPG game mode)" );
                    return;
                }
                if ( pDirector->isStarted() == false )
                {
                    writer.addLine( "target", "none (the SRPG game is not open)" ); // 전장은 판이 열린 뒤에만 있다
                    return;
                }
                const SRPGCatalog* const             pCatalog = pDirector->findCatalog();
                const vector<SRPGBattlefield::Unit>& listUnit = pDirector->getField().getUnits();
                for ( size_t unitIndex = 0; unitIndex < listUnit.size(); ++unitIndex )
                {
                    const SRPGBattlefield::Unit&             unit = listUnit[unitIndex];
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
                    formatstring( label, "unit %#", unitIndex );
                    writer.addLine( label.view(), value.view() );
                }
                const uint32 used = static_cast<uint32>( listUnit.size() );
                GrowthLogDebugLines::write( writer, pDirector->getGrowthLog(), GameplayDebugTarget::kMaxLines > used ? GameplayDebugTarget::kMaxLines - used : 0u );
            }
        };
    } // namespace

    SW_DEBUG_HUD_SECTION( tacticsGrowth, "tacticsgrowth", "Tactics growth (levels, xp, sources)", SRPGCursorComponentDebugSectionsInternal::kGrowthSectionOrder, DebugHUDSectionFlag::None, &SRPGCursorComponentDebugSectionsInternal::writeGrowth );
} // namespace sw
