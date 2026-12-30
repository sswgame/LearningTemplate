/**
 * @file MinimapComponentWatches.cpp
 * @brief `MinimapComponent` 의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Automation/Interface/AutomationComponentWatch.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"

#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/UI/Layout/CanvasPanel.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Client/HUD/MinimapComponent.h"
#include "Game/Framework/Client/HUD/MinimapMarkerComponent.h"

namespace sw
{
    namespace
    {
        struct MinimapComponentWatchesInternal
        {
            /** @brief 감시 값 `Minimap.ShownCount` — 미니맵(target) 패널에 보이는 점의 수입니다. */
            [[nodiscard]] static bool tryGetShownCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const MinimapComponent* pMinimap = query.findTargetComponent<MinimapComponent>( outValue );
                if ( pMinimap == nullptr )
                    return false;
                const CanvasPanel* pPanel = pMinimap->findPanel();
                if ( pPanel == nullptr )
                {
                    outValue.setText( "the minimap panel is not in an open HUD screen" );
                    return false;
                }
                uint32 shown = 0;
                for ( uint32 index = 0; index < pPanel->getChildCount(); ++index )
                {
                    shown += pPanel->getChild( index )->getVisibility() == WidgetVisibility::HitTestInvisible ? 1u : 0u;
                }
                outValue.setNumber( shown );
                return true;
            }

            /** @brief 감시 값 `Minimap.MarkerX` · `MarkerY` — 미니맵(target)에서 표시 오브젝트 key 가 놓일 자리(패널 반 크기의 비율, 오른쪽 · 아래 +)입니다. */
            [[nodiscard]] static bool tryGetMarker( const AutomationWatchQuery& query, AutomationWatchValue& outValue, bool bVertical )
            {
                const MinimapComponent* pMinimap = query.findTargetComponent<MinimapComponent>( outValue );
                if ( pMinimap == nullptr )
                    return false;
                const expected<const MinimapMarkerComponent*> marker = AutomationTarget::findComponent<const MinimapMarkerComponent>( query._pManager, query._key );
                if ( marker.has_value() == false )
                {
                    outValue.setText( StringUtil::toString( marker.error() ) );
                    return false;
                }
                const MinimapComponent::Placement placement = pMinimap->computeMarkerPlacement( **marker );
                outValue.setNumber( bVertical ? placement._offset._y : placement._offset._x );
                return true;
            }

            [[nodiscard]] static bool tryGetMarkerX( const AutomationWatchQuery& query, AutomationWatchValue& outValue ) { return tryGetMarker( query, outValue, false ); }

            [[nodiscard]] static bool tryGetMarkerY( const AutomationWatchQuery& query, AutomationWatchValue& outValue ) { return tryGetMarker( query, outValue, true ); }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( minimapShownCount, "Minimap.ShownCount", "Dots the minimap on target shows on its HUD panel", &MinimapComponentWatchesInternal::tryGetShownCount, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( minimapMarkerX, "Minimap.MarkerX", "Horizontal place of the marker object key on the minimap on target (-1..1, right is +)",
                               &MinimapComponentWatchesInternal::tryGetMarkerX, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( minimapMarkerY, "Minimap.MarkerY", "Vertical place of the marker object key on the minimap on target (-1..1, down is +)",
                               &MinimapComponentWatchesInternal::tryGetMarkerY, true, true, Simulation );
} // namespace sw
