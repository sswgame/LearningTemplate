/**
 * @file ForceFieldSubsystem.h
 * @brief 씬 하나의 힘장 원천 목록입니다. 지역 물리 필드 · 방사형 충격 · 전역 바람을 이펙트 · 천 · 바디가 여기서 읽습니다(언리얼 `RadialForceComponent` · Niagara 힘 모듈이 읽는 필드 자리).
 * @details 원천은 두 갈래다.
 *          - 지역 필드(`publishFieldList`): 지역 볼륨이 프레임마다 게시한다. 바디 · 캐릭터는 지역이 직접 `applyPhysicsField` 로 주므로 여기서 다시 읽지 않는다(이펙트 · 천만 읽는다).
 *          - 방사형 충격(`addRadialImpulse`): 짧은 시간(`kImpulseDuration`) 동안의 바깥(음수면 안쪽) 가속이다. 이펙트 · 천 · 바디 · 캐릭터가 모두 읽는다.
 *          바람은 켜진 `WindComponent` 하나를 프레임마다 한 번 읽어 둔다. 바디를 미는 세기(`WindSettings::_bodyPush`)가 0 이면 바디에는 아무것도 주지 않는다.
 *          게시 · 읽기는 병렬 틱에서 불러도 된다. 게시는 잠금 아래 다음 `update` 를 기다리는 칸에 들고, 읽기는 `update` 만 바꾸는 이번 프레임 목록을 잠금 없이 본다
 *          (읽는 쪽이 수백이라 읽기마다 잠그면 워커가 한 잠금에서 돈다. 틱 순서에 따라 이번 · 지난 프레임 값을 섞어 읽지도 않는다).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/SpinLock.h"
#include "Core/Container/array.h"
#include "Core/Container/map.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Physics/Wind/WindComponent.h"

#include "shared/vfx/vfx_module_math.hlsli"

namespace sw
{
    class GameObjectManager;
    struct PhysicsFieldSample;

    /** @class ForceFieldSubsystem @brief 파일 머리말 참고. */
    class SW_API ForceFieldSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived(); ///< 지역 필드는 프레임마다 다시 게시되고 충격은 0.1 초라 키에 싣지 않는다.
        /** @brief 이 서비스의 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        SW_SUBSYSTEM_NAME( "ForceFieldSubsystem" );

        static constexpr Duration kImpulseDuration = Duration::fromMilliseconds( 100 ); ///< 방사형 충격이 힘을 주는 시간 — 속도 변화를 이 시간에 나눠 준다

        explicit ForceFieldSubsystem( GameObjectManager& manager );
        ~ForceFieldSubsystem() override = default;

        ForceFieldSubsystem( const ForceFieldSubsystem& )            = delete;
        ForceFieldSubsystem& operator=( const ForceFieldSubsystem& ) = delete;

        /** @brief 바람을 다시 읽고 그사이 게시된 필드 · 충격을 이번 프레임 목록에 올리며 시간이 다한 충격을 지웁니다. */
        void update( GameSeconds deltaTime ) override;
        void onSceneCleared() override;
        void onWorldOriginShifted( const float3& delta ) override;

        /** @brief 게시자 @p ownerID 의 지역 필드를 다음 `update` 부터 @p listField 로 바꿉니다. 비우면 지웁니다. */
        void publishFieldList( uint64 ownerID, vector<shadermath::VFXForceField> listField );
        /** @brief 게시자 @p ownerID 의 지역 필드를 지웁니다. */
        void removeFieldList( uint64 ownerID ) { publishFieldList( ownerID, {} ); }
        /**
         * @brief @p center 반지름 @p radius 안에 바깥쪽 속도 @p speed(m/s, 음수면 흡인)를 다음 `update` 부터 줍니다. 가장자리로 갈수록 직선으로 줄어듭니다. 반지름 · 속도가 0 이면 아무것도 하지 않습니다.
         * @details @p bPushBodies 가 false 면 이펙트 · 천만 읽는다(속도를 이미 직접 받은 강체가 두 번 밀리지 않는다).
         */
        void addRadialImpulse( const float3& center, float32 radius, float32 speed, bool bPushBodies = true );

        /** @brief @p position 에 가까운 원천(충격 먼저, 그다음 지역 필드)을 `SW_VFX_MAX_FORCE_FIELD` 개까지 담습니다. */
        void collectFieldList( const float3& position, vector<shadermath::VFXForceField>& outListField ) const;
        /**
         * @brief @p position 의 공기 속도 @p airVelocity 에 힘장을 더한 값입니다(천 — 속도로만 힘을 받는 쪽).
         * @details 지역 필드는 1 초 동안의 속도 변화를, 충격은 `addRadialImpulse` 의 속도를 그대로 더합니다.
         */
        float3 computeAirVelocity( const float3& position, const float3& airVelocity ) const;
        /** @brief @p position 을 덮은 지역 필드의 중력 배율입니다(바디와 같은 `PhysicsFieldSample::combine` 규칙). 속도로 옮길 수 없어 천이 따로 읽습니다. 없으면 1 입니다. */
        float32 computeGravityScale( const float3& position ) const;
        /** @brief 이번 프레임에 읽을 지역 필드나 충격이 있으면 true 입니다. 점마다 재는 쪽이 먼저 봅니다. */
        [[nodiscard]] bool hasSource() const { return _listField.empty() == false || _listImpulse.empty() == false; }
        /** @brief 씬에 바람 컴포넌트가 있으면 true 입니다. */
        [[nodiscard]] bool hasWind() const { return _bHasWind == SW_TRUE; }
        /** @brief 지금 바람의 @p position 속도(m/s, 돌풍 포함)입니다. 바람 컴포넌트가 없으면 0 입니다 — 바람을 힘으로 받는 쪽(천 · 돛 · 이펙트 · 바디)은 모두 이 값을 읽습니다. */
        float3 computeWindVelocity( const float3& position ) const;
        /** @brief 바디 · 캐릭터가 @p position 에서 받을 바람 · 충격 표본입니다(지역 필드는 뺀다). 없으면 중립입니다. */
        PhysicsFieldSample computeBodySample( const float3& position ) const;

        /** @brief 지금 게시된 지역 필드 수입니다(감시 값 · 테스트). */
        uint32 getFieldCount() const;
        /** @brief 지금 살아 있는 충격 수입니다(다음 `update` 를 기다리는 것 포함). */
        uint32 getImpulseCount() const;

    private:
        /** @brief 살아 있는 충격 하나입니다. */
        struct Impulse
        {
            shadermath::VFXForceField _field;
            float32                   _remaining;   ///< 남은 게임 초
            float32                   _share;       ///< 이번 프레임에 주는 가속의 몫(0..1) — 가속 × 프레임 길이의 합이 게시한 속도가 된다
            bool                      _bPushBodies; ///< NOLINT(sw-bool-flag): 집합체다(중괄호 초기화) — 비트필드는 기본값을 둘 수 없다
        };

        /** @brief 이번 프레임 목록의 원천 하나를 가리킵니다. */
        struct Source
        {
            const shadermath::VFXForceField* _pField;
            float32                          _share;    ///< 충격이 이번 프레임에 주는 몫(지역 필드는 1)
            float32                          _distance; ///< 읽는 자리에서 감싸는 상자까지의 거리(m)
        };
        /** @brief 읽는 자리에 가까운 원천입니다. 힙을 쓰지 않는다 — 천 · 격자 변형은 점마다 부른다. */
        struct NearestSourceList
        {
            array<Source, SW_VFX_MAX_FORCE_FIELD> _arrSource{};
            uint32                                _count{ 0 };

            /** @brief 가까운 순서를 지키며 넣습니다. 가득 찼으면 가장 먼 것을 밀어냅니다. */
            void insert( const Source& source );
        };

        /** @brief @p position 에 가까운 원천(충격 먼저, 그다음 지역 필드)을 상한까지 고릅니다. */
        NearestSourceList findNearest( const float3& position ) const;

    private:
        GameObjectManager*                _pManager;
        vector<shadermath::VFXForceField> _listField;   ///< 이번 프레임의 지역 필드(게시자 id 순). `update` 만 바꾸므로 잠금 없이 읽는다
        vector<Impulse>                   _listImpulse; ///< 이번 프레임의 충격. 위와 같다
        WindSettings                      _wind;
        float32                           _windTime; ///< 돌풍 위상의 시간(게임 초)
        uint8                             _bHasWind : 1;

        mutable SpinLock                                             _lock; ///< 아래 게시 칸
        map<uint64, vector<shadermath::VFXForceField>> _mapPublished SW_GUARDED_BY( _lock );
        vector<Impulse> _listPendingImpulse                          SW_GUARDED_BY( _lock );
        bool _bPublishedDirty                                        SW_GUARDED_BY( _lock ); ///< NOLINT(sw-bool-flag): 잠금 아래 칸이라 `_bHasWind` 와 비트를 나누지 않는다
    };
} // namespace sw
