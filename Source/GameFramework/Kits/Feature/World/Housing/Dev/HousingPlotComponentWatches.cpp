/**
 * @file HousingPlotComponentWatches.cpp
 * @brief `HousingPlotComponent` 의 자동화 감시 값입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Automation/Watch/AutomationWatch.h"
#include "Engine/Automation/Watch/AutomationWatchComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Reflection/EnumName.h"
#include "Engine/Serialization/Serializer/Archive.h"

#include "GameFramework/Kits/Feature/World/Housing/Component/HousingPlotComponent.h"

namespace sw
{
    namespace
    {
        struct HousingPlotComponentWatchesInternal
        {
            static constexpr float32 kCentimeterPerMeter = 100.0f; ///< `Housing.Placement` 는 정수 cm 로 적는다

            static const HousingPlotComponent* findTarget( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return query.findTargetComponent<HousingPlotComponent>( "housing plot", outValue );
            }

            /** @brief 감시 값 `Housing.PlacementCount` 입니다. */
            [[nodiscard]] static bool readPlacementCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const HousingPlotComponent* pPlot = findTarget( query, outValue );
                if ( pPlot == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( pPlot->getLayout().getPlacements().size() ) );
                return true;
            }

            /** @brief 감시 값 `Housing.ViewCount` 입니다. 서 있는 부품 뷰 수(배치 수와 같아야 한다). */
            [[nodiscard]] static bool readViewCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const HousingPlotComponent* pPlot = findTarget( query, outValue );
                if ( pPlot == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( pPlot->getViewCount() ) );
                return true;
            }

            /** @brief 감시 값 `Housing.Funds` 입니다. 카탈로그 통화의 잔액입니다. */
            [[nodiscard]] static bool readFunds( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const HousingPlotComponent* pPlot = findTarget( query, outValue );
                if ( pPlot == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( pPlot->getFunds() ) );
                return true;
            }

            /** @brief 감시 값 `Housing.LastResult` 입니다. 마지막 미리보기 · 편집의 결과 이름(배치 불가 까닭)입니다. */
            [[nodiscard]] static bool readLastResult( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const HousingPlotComponent* pPlot = findTarget( query, outValue );
                if ( pPlot == nullptr )
                    return false;
                outValue.setEnum( pPlot->getLastResult() );
                return true;
            }

            /** @brief 감시 값 `Housing.GhostPlaceable` 입니다. 고스트가 서 있고 놓을 수 있으면 1 입니다. */
            [[nodiscard]] static bool readGhostPlaceable( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const HousingPlotComponent* pPlot = findTarget( query, outValue );
                if ( pPlot == nullptr )
                    return false;
                outValue.setNumber( pPlot->isGhostPlaceable() ? 1.0 : 0.0 );
                return true;
            }

            /** @brief 감시 값 `Housing.LandBound` 입니다. 부지가 판 상태의 공유 땅을 차지했으면 1 입니다. */
            [[nodiscard]] static bool readLandBound( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const HousingPlotComponent* pPlot = findTarget( query, outValue );
                if ( pPlot == nullptr )
                    return false;
                outValue.setNumber( pPlot->getLayout().hasClaimedLand() ? 1.0 : 0.0 );
                return true;
            }

            /** @brief 감시 값 `Housing.Placement` 입니다. 배치 id `key` 의 "x(cm) z(cm) 층 요(도)" 입니다(스냅 결과). 없는 id 면 값이 없습니다. */
            [[nodiscard]] static bool readPlacement( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const HousingPlotComponent* pPlot = findTarget( query, outValue );
                if ( pPlot == nullptr )
                    return false;
                int32                   placementID = 0; // 배치 id 는 1 이상이다(개발 명령의 인자 규칙과 같다)
                const bool              bValidID    = StringUtil::parseInt( string( query._key ), placementID ) && placementID > 0;
                const HousingPlacement* pPlacement  = bValidID ? pPlot->getLayout().findPlacement( static_cast<uint32>( placementID ) ) : nullptr;
                if ( pPlacement == nullptr )
                {
                    outValue.setText( "no such placement" );
                    return false;
                }
                // 정수(cm · 도)로 적는다 — 실수 표기가 바뀌어도 시나리오의 글 비교가 흔들리지 않는다.
                const HousingTransform&                  transform = pPlacement->_transform;
                const int32                              xCm       = static_cast<int32>( MathUtil::round( transform._position._x * kCentimeterPerMeter ) );
                const int32                              zCm       = static_cast<int32>( MathUtil::round( transform._position._y * kCentimeterPerMeter ) );
                const int32                              yawDegree = static_cast<int32>( MathUtil::round( transform._yaw * MathUtil::kRadianToDegree ) );
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "%# %# %# %#", xCm, zCm, transform._level, yawDegree );
                outValue.setText( textBuilder.view() );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( housingPlacementCount, "Housing.PlacementCount", "Placements on the target housing plot", &HousingPlotComponentWatchesInternal::readPlacementCount, true, false );
    SW_AUTOMATION_QUERY_WATCH( housingViewCount, "Housing.ViewCount", "Part objects standing for the target housing plot", &HousingPlotComponentWatchesInternal::readViewCount, true, false );
    SW_AUTOMATION_QUERY_WATCH( housingFunds, "Housing.Funds", "Balance of the target housing plot's wallet", &HousingPlotComponentWatchesInternal::readFunds, true, false );
    SW_AUTOMATION_QUERY_WATCH( housingLastResult, "Housing.LastResult", "Result of the target housing plot's last preview or edit", &HousingPlotComponentWatchesInternal::readLastResult, true,
                               false );
    SW_AUTOMATION_QUERY_WATCH( housingGhostPlaceable, "Housing.GhostPlaceable", "1 when the target housing plot's ghost stands where the part can go",
                               &HousingPlotComponentWatchesInternal::readGhostPlaceable, true, false );
    SW_AUTOMATION_QUERY_WATCH( housingLandBound, "Housing.LandBound", "1 when the target housing plot claimed its cells on the shared land", &HousingPlotComponentWatchesInternal::readLandBound,
                               true, false );
    SW_AUTOMATION_QUERY_WATCH( housingPlacement, "Housing.Placement", "\"xCm zCm level yawDegrees\" of placement id key on the target housing plot",
                               &HousingPlotComponentWatchesInternal::readPlacement, true, true );
} // namespace sw
