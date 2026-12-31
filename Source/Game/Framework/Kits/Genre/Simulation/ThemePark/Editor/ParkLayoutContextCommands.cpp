/**
 * @file ParkLayoutContextCommands.cpp
 * @brief ThemePark 확장의 맥락 메뉴 명령을 등록합니다. 계층 창 · 씬 뷰의 오브젝트와 씬 뷰 빈 곳에서 가장 가까운 배치 놀이기구를 알려 줍니다.
 * @details 레벨 디자이너가 오브젝트를 놀이기구 옆에 둘 때 배치 파일(*.parklayout.xml)의 어느 놀이기구와 얼마나 떨어졌는지 본다.
 *          배치 미리보기(`ParkLayoutPreviewSubsystem`)가 키트 로더로 읽은 놀이기구 목록을 쓰고, 읽힌 놀이기구가 없으면 항목은 꺼진다.
 *          코어 명령과 같은 등록 줄(`SW_EDITOR_COMMAND`)이다 — 확장 모듈이 내려가면 정적 등록자가 명령을 빼므로 핫 리로드 뒤에도 지난 모듈의 함수를 부르지 않는다.
 */
#include "pch.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Commands/Scene/EditorGameObjectCommands.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Editor/Model/ParkLayoutPreviewSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct ParkLayoutContextCommandsInternal
        {
            /**
             * @brief 놀이기구가 읽혀 있는 미리보기입니다. 없거나 비어 있으면 nullptr 입니다.
             * @details 여기서 읽는다 — 읽기가 패널 · 시각화를 그릴 때만 일어나 둘을 켠 적이 없으면 데이터가 있어도 메뉴가 꺼져 있었다. 바뀌지 않았으면 다시 읽지 않는다.
             */
            static const ParkLayoutPreviewSubsystem* findLoadedPreview()
            {
                ParkLayoutPreviewSubsystem* pPreview = EditorSubsystem::findSubsystem<ParkLayoutPreviewSubsystem>();
                if ( pPreview == nullptr )
                    return nullptr;
                (void)pPreview->refresh(); // 결과는 아래 isLoaded 로 본다
                const bool bPreviewUnavailable = pPreview->isLoaded() == false || pPreview->getRides().empty();
                if ( bPreviewUnavailable )
                    return nullptr;
                return pPreview;
            }

            /** @brief 메뉴 대상의 월드 위치를 구합니다. 오브젝트 메뉴면 누른 오브젝트(없으면 주 선택)의 주 SceneComponent, 뷰포트 메뉴면 바닥 교점입니다. */
            [[nodiscard]] static bool tryGetTargetPosition( const EditorCommandTarget& target, float3& outPosition )
            {
                if ( target._type == EditorCommandTargetType::GameObject )
                {
                    const GameObject*     pObject    = EditorGameObjectCommands::findTargetObject( target );
                    const SceneComponent* pSceneComp = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
                    if ( pSceneComp == nullptr )
                        return false;
                    outPosition = pSceneComp->getWorldPosition();
                    return true;
                }
                if ( target._bHasWorldPosition == false )
                    return false;
                outPosition = target._worldPosition;
                return true;
            }

            static bool isNearestRideEnabled( const EditorCommandTarget& target )
            {
                // 대상을 먼저 본다 — 프레임마다 도는 켜짐 묶음(대상 없음)이 미리보기를 읽으면 씬이 바뀐 프레임마다 미니게임 정의를 모두 읽었다. 읽기는 메뉴를 열 때만 한다.
                float3 position{};
                return tryGetTargetPosition( target, position ) && findLoadedPreview() != nullptr;
            }

            /** @brief 대상 위치에서 가장 가까운 놀이기구(바닥 평면 거리)를 로그로 알립니다. */
            static void logNearestRide( const EditorCommandTarget& target )
            {
                const ParkLayoutPreviewSubsystem* pPreview = findLoadedPreview();
                float3                            position{};
                if ( pPreview == nullptr || tryGetTargetPosition( target, position ) == false )
                    return;

                float32      distance{ 0.0f };
                const uint32 nearest = pPreview->getModel().findNearestRide( position, distance );
                if ( nearest == ParkLayoutViewModel::kNoRide )
                    return;
                const ParkRidePreview& ride = pPreview->getRides()[nearest];
                SW_LOG_INFO_ID( "ParkLayoutContextMenu.NearestParkRideM", "Nearest park ride to (%#, %#, %#): '%#' at %# m (cost %#, capacity %#)", position._x, position._y, position._z, ride._name.c_str(), distance,
                                ride._buildCost, ride._capacity );
            }
        };
    } // namespace

    // 오브젝트 메뉴(계층 창 · 씬 뷰의 오브젝트 위)와 뷰포트 메뉴(씬 뷰 빈 곳). 순서 9100 — 코어 항목 아래 구분선 뒤다.
    SW_EDITOR_COMMAND( ParkNearestRideObject, "themepark.nearestRide.object", "Nearest Park Ride", "Logs the park ride closest to this object and its distance",
                       EditorCommandInfo( "ThemePark" ).inContextMenu( EditorCommandTargetType::GameObject, 9100 ),
                       &ParkLayoutContextCommandsInternal::logNearestRide, &ParkLayoutContextCommandsInternal::isNearestRideEnabled, NoScene, nullptr );
    SW_EDITOR_COMMAND( ParkNearestRideViewport, "themepark.nearestRide.viewport", "Nearest Park Ride", "Logs the park ride closest to the point that was clicked and its distance",
                       EditorCommandInfo( "ThemePark" ).inContextMenu( EditorCommandTargetType::Viewport, 9100 ),
                       &ParkLayoutContextCommandsInternal::logNearestRide, &ParkLayoutContextCommandsInternal::isNearestRideEnabled, NoScene, nullptr );
} // namespace sw::editor
