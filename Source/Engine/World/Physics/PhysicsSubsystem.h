/**
 * @file PhysicsSubsystem.h
 * @brief 물리 엔진 서비스입니다. 설정 테이블을 읽고, 백엔드(3D 는 Jolt, 2D 는 Box2D)를 초기화하고, 씬을 만들어 줍니다.
 * @details 백엔드를 고르는 곳은 여기 하나다(`createScene3D`, `createScene2D`). 다른 엔진 코드는 `IPhysicsScene3D` 와 `IPhysicsScene2D` 만 본다.
 *          엔진에서는 서브시스템 `Physics` 이고(설정 표는 리소스, Jolt 잡은 태스크라 Resource · Task 뒤에 선다), 씬(`GameObjectManager` 의
 *          `ScenePhysicsSubsystem`)은 그보다 먼저 사라진다(Scene 단계가 Physics 에 의존한다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSettings.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AssetID;

    /** @class PhysicsSubsystem @brief 물리 서비스입니다. 파일 머리말 참고. */
    REFLECT( DevReflect )
    class SW_API PhysicsSubsystem : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        PhysicsSubsystem();
        ~PhysicsSubsystem() override;

        PhysicsSubsystem( const PhysicsSubsystem& )            = delete;
        PhysicsSubsystem& operator=( const PhysicsSubsystem& ) = delete;

        // Subsystem — 기동 단계 `Physics`. 엔진 기본 에셋 표의 설정(`EngineDefaultAssets::_physicsSettings`)으로 선다.
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "Physics", MemoryTag::Physics );

        SubsystemInitResult initializeSubsystem() override;
        void                shutdownSubsystem() override { shutdown(); }
        /** @brief 병렬 스텝이 태스크를 쓰고, 에셋(메시 셰이프 캐시)을 읽으므로 에셋 매니저 뒤에 선다. */
        span<const utf8* const> getSubsystemDependencies() const override;
        /** @brief 씬 매니저는 물리 뒤에 선다 — 낮은 층인 씬이 기능 이름을 적지 않게 기능 쪽이 적는다. */
        span<const utf8* const> getSubsystemDependents() const override;
        SubsystemHostMask       getSubsystemHost() const override { return SubsystemHostMask::All; }

        /** @brief 올라와 있으면 true 입니다. */
        bool isInitialized() const { return _bInitialized; }

        /** @brief 지금 설정으로 3D 씬을 만듭니다. 올라와 있지 않으면 nullptr 입니다. */
        unique_ptr<IPhysicsScene3D> createScene3D() const;
        /** @brief 지금 설정으로 2D 씬을 만듭니다. */
        unique_ptr<IPhysicsScene2D> createScene2D() const;

        /** @brief 읽은 설정 표입니다. */
        const PhysicsSettings& getSettings() const { return _settings; }
        /** @brief 설정을 바꿉니다. 이미 있는 씬에는 적용되지 않으며(새로 만드는 씬부터 적용), 검사에 실패하면 바꾸지 않고 false 를 반환합니다. */
        [[nodiscard]] bool setSettings( const PhysicsSettings& settings );

        /**
         * @brief 설정된 3D 중력(m/s²)을 반환합니다. 엔진 서비스가 묶여 있으면 이 서비스의 설정 테이블(`physics_settings.xml`)을, 없으면(도구나 서비스 없는 테스트) 설정 테이블 기본값을 씁니다.
         * @details 물리 바깥에서 중력을 쓰는 계산(탄도, 파괴 하중, 코스터, 파도 분산, 스프링 체인)은 값을 따로 적지 않고 이 함수 하나를 읽는다
         *          (언리얼의 `UWorld::GetGravityZ` 가 프로젝트 물리 설정 한 곳을 읽는 것과 같다).
         */
        static float3 getConfiguredGravity();
        /** @brief `getConfiguredGravity()` 의 크기(m/s²)입니다. 아래(-Y) 방향만 쓰는 계산이 읽습니다. */
        static float32 getConfiguredGravityMagnitude();
        /** @brief 땅 광선의 층 마스크입니다(`PhysicsSettings::_listGroundQueryLayer`). 설정을 적용할 때 한 번 만든다. 질의하는 쪽은 `ScenePhysicsSubsystem::getGroundQueryLayerMask` 로 읽는다. */
        PhysicsLayerMask getGroundQueryLayerMask() const { return _groundQueryLayerMask; }
        /** @brief 트레이스 채널의 층 마스크입니다. 설정을 적용할 때 채널마다 한 번 만든다. 모르는 이름 · 오브젝트 채널이면 오류를 남기고 없음입니다. */
        [[nodiscard]] optional<PhysicsLayerMask> findTraceLayerMask( const hashed_string& traceChannel ) const;

    private:
        /** @brief 트레이스 채널 하나와 그 채널을 막는 층입니다. */
        struct TraceLayerMask
        {
            hashed_string    _channel;
            PhysicsLayerMask _layers;
        };

        /** @brief 검사를 지난 설정을 들이고 거기서 나오는 층 마스크를 다시 만듭니다. 설정이 바뀌는 유일한 길이다. */
        void applySettings( const PhysicsSettings& settings );
        /** @brief 씬을 만들 수 있는지 봅니다(초기화 · 설정 검사). 아니면 @p pCaller 이름으로 알리고 false 입니다. */
        [[nodiscard]] bool canCreateScene( const PhysicsSettings& settings, const utf8* pCaller ) const;
        /**
         * @brief 설정 테이블을 읽고 백엔드를 초기화합니다. 테이블이 없거나 틀리면(모르는 이름, 빈 레이어 · 재질 표 등) 오류를 남기고 false 를 반환하며,
         *        백엔드를 초기화하지 못해도 false 를 반환합니다. 코드의 기본 표로 대신하지 않습니다.
         */
        [[nodiscard]] bool initialize( const AssetID& assetID );
        /** @brief 백엔드를 내립니다. 이 서비스로 만든 씬은 먼저 모두 사라져 있어야 합니다. */
        void shutdown();
        /** @brief 주어진 설정으로 3D 씬을 만듭니다(테스트와 미리보기 월드에 씁니다). 설정이 검사(`PhysicsSettings::validate`)에 지면 nullptr 입니다. */
        FUNCTION( TestCallable )
        unique_ptr<IPhysicsScene3D> createScene3DWith( const PhysicsSettings& settings ) const;
        /** @brief 주어진 설정으로 2D 씬을 만듭니다. 설정이 검사에 지면 nullptr 입니다. */
        FUNCTION( TestCallable )
        unique_ptr<IPhysicsScene2D> createScene2DWith( const PhysicsSettings& settings ) const;

    private:
        PhysicsSettings        _settings;
        PhysicsLayerMask       _groundQueryLayerMask; ///< `_settings` 에서 만든 값(`applySettings`)
        vector<TraceLayerMask> _listTraceLayerMask;   ///< 위와 같다 — 트레이스 채널마다 하나
        uint8                  _bInitialized : 1;

        SW_SUBSYSTEM_SLOT( PhysicsSubsystem, Required, GameVisible );
    };
} // namespace sw
