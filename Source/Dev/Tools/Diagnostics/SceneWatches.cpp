/**
 * @file SceneWatches.cpp
 * @brief 씬의 자동화 감시 값입니다(`Scene.*`: 오브젝트 수 · 프리미티브 수 · 올라 있는 스트리밍 셀 수 · 로드 큐 · HLOD 대리 · 전환 중 · 트랜스폼 해시 · 게임 카메라 요). 감시 값 레지스트리(`Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry`)가 Scene 보다 아래라 실행기가 대신 정의하지 않고 씬이 자기 감시 값을 등록합니다.
 * @details 감시 값과 결정성 진단 스위치(`gv_automationHashDump`)만 든 개발 장치라 DevTools 에 둔다 — 배포 구성은 이 파일을 짓지 않는다(`SW_DEV_ONLY_SOURCE_PATTERNS`).
 */
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Hash/Hash.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"
#include "Dev/Tools/DevToolsVariables.h"
#include "Dev/Tools/Diagnostics/SceneHLODCount.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/MissingComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"

namespace sw
{
    /** @brief 결정성이 깨졌을 때 원인 오브젝트를 찾는 진단 스위치입니다. 1 이면 `Scene.TransformHash` 를 읽을 때 오브젝트마다 이름과 위치를 로그로 남깁니다(두 실행의 로그를 비교한다). */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_automationHashDump, 0, "Scene.TransformHash 를 읽을 때 오브젝트마다 이름 · 위치를 로그로 (1=켜기, 결정성 진단)" );

    namespace
    {
        /** @brief `Scene.TransformHash` 가 위치를 자르는 단위(1 mm)입니다. */
        constexpr float32 kHashUnitsPerMeter = 1000.0f;
        /** @brief 해시 칸의 끝입니다. int64 최댓값(약 9.22e18) 아래라 바꾸는 순간 넘치지 않는다. */
        constexpr float32 kMaxHashUnits = 9.0e18f;

        /**
         * @brief 위치 한 축을 1 mm 칸 수로 바꿉니다. 물리가 터져 NaN · 무한대 · 터무니없이 먼 값이 오면 int64 변환이 미정의라 끝값으로 묶는다(NaN 은 음의 끝).
         * @details 범위 안 값은 예전과 같은 float32 계산이라 기록해 둔 해시(`<Record>`)가 그대로다.
         */
        [[nodiscard]] int64 quantizeCoordinate( float32 meters )
        {
            const float32 units = meters * kHashUnitsPerMeter;
            if ( -kMaxHashUnits < units && units < kMaxHashUnits )
                return MathUtil::roundToInt<int64>( units );
            return static_cast<int64>( 0.0f < units ? kMaxHashUnits : -kMaxHashUnits ); // NaN 은 비교가 거짓이라 음의 끝이다
        }

        /** @brief 감시 값 `Scene.ObjectCount` 입니다. 활성 씬의 오브젝트 수입니다(핫 리로드 · 백엔드 교체 앞뒤로 씬이 그대로인지 볼 때 씁니다). */
        [[nodiscard]] bool tryGetGameObjectCount( const GameObjectManager* pManager, float64& outValue )
        {
            if ( pManager == nullptr )
                return false;
            uint32 count = 0;
            pManager->forEachGameObject( DevSceneIterationAccess::getKey(), [&count]( const GameObject* /*pObject*/ )
            { ++count; } );
            outValue = static_cast<float64>( count );
            return true;
        }

        /** @brief 감시 값 `Scene.PrimitiveCount` 입니다. 등록된 메시 컴포넌트와 인스턴스 배치 항목의 수입니다 — 인스턴스는 오브젝트가 아니라 `Scene.ObjectCount` 에 들지 않는다. */
        [[nodiscard]] bool tryGetPrimitiveCount( const GameObjectManager* pManager, float64& outValue )
        {
            if ( pManager == nullptr )
                return false;
            outValue = static_cast<float64>( pManager->getPrimitiveRegistry().getLiveSlotCount() );
            return true;
        }

        /** @brief 감시 값 `Scene.MissingComponentCount` 입니다. 모르는 타입이라 원문만 맡아 둔 컴포넌트(`MissingComponent`) 수입니다. */
        [[nodiscard]] bool tryGetMissingComponentCount( const GameObjectManager* pManager, float64& outValue )
        {
            if ( pManager == nullptr )
                return false;
            uint32 count = 0;
            pManager->forEachGameObject( DevSceneIterationAccess::getKey(), [&count]( const GameObject* pObject )
            {
                pObject->forEachComponentOfType<MissingComponent>( [&count]( const MissingComponent* /*pMissing*/ )
                { ++count; } );
            } );
            outValue = static_cast<float64>( count );
            return true;
        }

        /** @brief 활성 씬의 하위 레벨 수 getter @p kRead 하나를 읽는 감시 값입니다. */
        template <uint32 ( SceneSubLevelSubsystem::*kRead )() const>
        [[nodiscard]] bool tryGetSceneSubLevelCount( const GameObjectManager* pManager, float64& outValue )
        {
            if ( pManager == nullptr )
                return false;
            outValue = static_cast<float64>( ( pManager->getSubsystem<SceneSubLevelSubsystem>().*kRead )() );
            return true;
        }

        /** @brief 감시 값 `Scene.LoadedCellCount` 입니다. 활성 씬 바탕 격자의 올라 있는 셀 수입니다. */
        [[nodiscard]] bool tryGetSceneLoadedCellCount( const GameObjectManager* pManager, float64& outValue )
        {
            if ( pManager == nullptr )
                return false;
            outValue = static_cast<float64>( pManager->getSubsystem<SceneStreamingSubsystem>().getHostGrid().getLoadedCellCount() );
            return true;
        }

        /** @brief 활성 씬 바탕 격자의 HLOD 대리 수 @p kCount 하나를 읽는 감시 값입니다. */
        template <uint32 SceneHLODCount::* kCount>
        [[nodiscard]] bool tryGetSceneHLODCount( const GameObjectManager* pManager, float64& outValue )
        {
            if ( pManager == nullptr )
                return false;
            outValue = static_cast<float64>( SceneHLODCount::count( pManager->getSubsystem<SceneStreamingSubsystem>().getHostGrid() ).*kCount );
            return true;
        }

        /** @brief 감시 값 `Scene.WorldOriginX` · `Scene.WorldOriginZ` 입니다. 활성 씬의 월드 원점(절대 = 로컬 + 원점)입니다 — 원점 이동 시나리오가 옮긴 뒤 본다. */
        template <float64 double3::* kAxis>
        [[nodiscard]] bool tryGetSceneWorldOrigin( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const Scene* pScene = engine::ActiveSceneUtil::findActiveScene();
            if ( pScene == nullptr )
                return false;
            outValue = pScene->getWorldOrigin().*kAxis;
            return true;
        }

        /** @brief 감시 값 `Scene.PendingCellCount` 입니다. 원점 반경 안이라 올리려는데 아직 오르지 않은 셀 조각 수(로드 큐 `SceneStreamingSubsystem::Grid::collectLoadQueue` 의 줄 수)입니다. */
        [[nodiscard]] bool tryGetScenePendingCellCount( const GameObjectManager* pManager, float64& outValue )
        {
            if ( pManager == nullptr )
                return false;
            vector<SceneStreamingSubsystem::LoadQueueEntry> listEntry;
            pManager->getSubsystem<SceneStreamingSubsystem>().getHostGrid().collectLoadQueue( listEntry );
            outValue = static_cast<float64>( listEntry.size() );
            return true;
        }

        /**
         * @brief 감시 값 `Scene.Transitioning` 입니다. 비동기 씬 로드나 전환이 진행 중이면 1 입니다.
         * @details 씬 열기(`scene.open`)는 요청만 하고 돌아온다. 이미 같은 상태의 씬이 열려 있으면 다른 감시 값에 차이가 나타나지 않으므로, 열기가 끝났는지는 이 감시 값이 0 인 것으로 본다.
         */
        [[nodiscard]] bool tryGetSceneTransitioning( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const SceneSubsystem* pSceneManager = engine::EngineScopeUtil::findSubsystem<SceneSubsystem>();
            if ( pSceneManager == nullptr )
                return false;
            outValue = pSceneManager->isTransitioning() ? 1.0 : 0.0;
            return true;
        }

        /**
         * @brief 감시 값 `Scene.CameraYaw` 입니다. 활성 씬의 게임 카메라가 보는 방향의 요(도, 월드 +Z 가 0, +X 쪽이 양수)입니다.
         * @details 마우스 시선 시나리오(커서 잠금 중 원시 입력)가 시선이 실제로 돌았는지 본다 — 입력 수만으로는 게임 카메라에 닿았는지 모른다. 카메라가 없으면 읽지 못한다.
         */
        [[nodiscard]] bool tryGetSceneCameraYaw( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const Scene*           pScene  = engine::ActiveSceneUtil::findActiveScene();
            const CameraComponent* pCamera = pScene != nullptr ? pScene->getActiveGameCamera() : nullptr;
            if ( pCamera == nullptr )
                return false;
            const float3 forward = pCamera->getCameraForward();
            outValue             = static_cast<float64>( MathUtil::toDegree( OrientationUtil::computeYaw( forward ) ) );
            return true;
        }

        /**
         * @brief 감시 값 `Scene.TransformHash` 입니다. 활성 씬 오브젝트마다 (이름, 1 mm 로 자른 월드 위치)를 해시해 더한 32 비트 값입니다.
         * @details 오브젝트 순서 · id 와 무관하다(합). 같은 시나리오를 같은 고정 틱으로 돌리면 백엔드와 상관없이 같아야 한다 — 게임 상태는 CPU 에서만 정해진다.
         *          32 비트라 `float64` 에 정확히 담기고 `equals` · `<Record>` 로 비교할 수 있다.
         */
        [[nodiscard]] bool tryGetSceneTransformHash( const GameObjectManager* pManager, float64& outValue )
        {
            if ( pManager == nullptr )
                return false;
            uint32 sum = 0;
            pManager->forEachGameObject( DevSceneIterationAccess::getKey(), [&sum]( const GameObject* pObject )
            {
                const SceneComponent* pScene   = pObject->getPrimarySceneComponent();
                const float3          position = pScene != nullptr ? pScene->getWorldPosition() : float3{};
                // 이름 해시를 첫 상태로 둔다. 시나리오가 기록한 값(`<Record>`)이 그대로다.
                Hasher hasher{ static_cast<uint64>( pObject->getName().getHash() ) };
                hasher.add( quantizeCoordinate( position._x ) );
                hasher.add( quantizeCoordinate( position._y ) );
                hasher.add( quantizeCoordinate( position._z ) );
                sum += static_cast<uint32>( RandomMix::mix64( hasher.finish() ) );
                if ( gv_automationHashDump != 0 )
                    SW_LOG_INFO_ID( "Automation.HashItem", "[Scenario] hash item %# %# %# %#", pObject->getName().c_str(), position._x, position._y, position._z );
            } );
            outValue = static_cast<float64>( sum );
            return true;
        }
    } // namespace

    SW_AUTOMATION_WATCH( gameObjectCount, "Scene.ObjectCount", "Objects in the active scene", &tryGetGameObjectCount, Simulation );
    SW_AUTOMATION_WATCH( scenePrimitiveCount, "Scene.PrimitiveCount", "Mesh components and mesh instance batch entries registered in the active scene", &tryGetPrimitiveCount, Simulation );
    SW_AUTOMATION_WATCH( sceneMissingComponentCount, "Scene.MissingComponentCount", "Components of the active scene whose type is unknown and whose saved text is kept", &tryGetMissingComponentCount,
                         Simulation );
    // 셀 경계 시나리오가 원점을 옮긴 뒤 셀이 오르고 내렸는지를 기다린다. 셀을 스트리밍하지 않으면 0 이다.
    SW_AUTOMATION_WATCH( sceneLoadedCellCount, "Scene.LoadedCellCount", "Streaming cell fragments of the active scene that are loaded (built and shown) - 0 when it does not stream cells",
                         &tryGetSceneLoadedCellCount, Simulation );
    SW_AUTOMATION_WATCH( scenePendingCellCount, "Scene.PendingCellCount", "Streaming cell fragments within a source radius that are not loaded yet (the load queue; world.streamqueue lists them)",
                         &tryGetScenePendingCellCount, Simulation );
    SW_AUTOMATION_WATCH( sceneHLODCount, "Scene.HLODCount", "Streaming cell fragments that have an HLOD proxy (static meshes merged into instanced meshes at cook time)",
                         &tryGetSceneHLODCount<&SceneHLODCount::_total>, Simulation );
    SW_AUTOMATION_WATCH( sceneHLODShownCount, "Scene.HLODShownCount", "HLOD proxies drawn in place of a cell fragment that is not loaded",
                         &tryGetSceneHLODCount<&SceneHLODCount::_shown>, DrawnFrame );
    SW_AUTOMATION_WATCH( sceneSubLevelCount, "Scene.SubLevelCount", "Runtime sub-levels of the active scene, including ones still building or being removed",
                         &tryGetSceneSubLevelCount<&SceneSubLevelSubsystem::getSubLevelCount>, Simulation );
    SW_AUTOMATION_WATCH( sceneLoadedSubLevelCount, "Scene.LoadedSubLevelCount", "Runtime sub-levels of the active scene that are built and shown",
                         &tryGetSceneSubLevelCount<&SceneSubLevelSubsystem::getLoadedSubLevelCount>, Simulation );
    SW_AUTOMATION_WATCH( sceneWorldOriginX, "Scene.WorldOriginX", "Absolute X of the active scene's world origin (m) - object positions are local to it", &tryGetSceneWorldOrigin<&double3::_x>, Simulation );
    SW_AUTOMATION_WATCH( sceneWorldOriginZ, "Scene.WorldOriginZ", "Absolute Z of the active scene's world origin (m) - object positions are local to it", &tryGetSceneWorldOrigin<&double3::_z>, Simulation );
    SW_AUTOMATION_WATCH( sceneCameraYaw, "Scene.CameraYaw", "Yaw (degrees) the active scene's game camera looks along (world +Z is 0, toward +X is positive)", &tryGetSceneCameraYaw, Simulation );
    // 활동 수 없음: 비동기 씬 로드는 워커 잡 하나가 다 지은 씬을 끝에 넘긴다 — 프리로드 진행(`SceneSubsystem::tryGetLoadProgress`)은 쿠킹한 프리로드 목록이 있을 때만 있어 Dev 실행에서는 낼 수 없다.
    SW_AUTOMATION_WALL_WATCH( sceneTransitioning, "Scene.Transitioning", "1 while an asynchronous scene load or transition is in flight", &tryGetSceneTransitioning, nullptr, Simulation );
    SW_AUTOMATION_WATCH( sceneTransformHash, "Scene.TransformHash", "Order-independent hash of every object's name and world position (1 mm) - equal across backends",
                         &tryGetSceneTransformHash, Simulation );
} // namespace sw
