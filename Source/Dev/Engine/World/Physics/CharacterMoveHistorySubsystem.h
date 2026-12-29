/**
 * @file CharacterMoveHistorySubsystem.h
 * @brief 캐릭터 이동 디버거의 스텝 기록입니다. 엔진 창구 `ICharacterMoveListener` 에 걸려 캐릭터마다 최근 스텝(넘긴 속도 · 결과)을 고정 용량 고리에 적는다.
 * @details EngineDev 에 있어 배포 구성에는 없다(배포 엔진의 칸은 비어 스텝마다 칸 읽기 하나다). 켜고 끄기는 개발 명령 `movement.history`, 읽기는 HUD 섹션 `movement` 다.
 *          언리얼 CharacterMovement 의 `p.VisualizeMovement` 처럼 전역 스위치다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/World/Physics/Component/CharacterControllerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class CharacterMoveHistorySubsystem
     * @brief 캐릭터 컨트롤러의 스텝 기록입니다. 켜짐은 테스트 전역 변수 `gv_movementHistory` 이고, 자동화 단계가 시작 값으로 되돌린다.
     * @details 물리 워커가 캐릭터마다 동시에 적으므로 잠금 하나가 표를 지킨다. 꺼도 기록은 남는다(HUD 가 마지막 기록을 계속 보인다). 게임 인스턴스 경계마다 비운다.
     *          캐릭터는 컴포넌트 핸들의 두 id 로 가린다. 주소로 가리면 놓인 컴포넌트 자리에 새로 만든 캐릭터가 앞 기록을 물려받는다.
     */
    REFLECT( DevReflect )
    class SW_DEV_ENGINE_API CharacterMoveHistorySubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 스텝 기록 한 칸입니다(이동 디버거가 미끄러짐 · 벽 걸림 · 착지 판정을 전후로 본다). */
        struct MoveRecord
        {
            float3                  _stepVelocity{}; ///< 이 스텝이 백엔드에 넘긴 속도(요청 + 루트 모션 + 면 + 공중 관성, 수직 포함)
            PhysicsCharacterState3D _result{};       ///< 그 결과
        };

        static constexpr uint32                   kCapacity        = 8;                                        ///< 캐릭터마다 남기는 스텝 수
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 진단 기록
        SW_SUBSYSTEM_NAME( "CharacterMoveHistorySubsystem", MemoryTag::Physics );

        CharacterMoveHistorySubsystem();

        void        resetGameInstanceState( GameInstanceBoundary boundary ) override;
        const utf8* findGameInstanceStateName() const override;

        /** @brief 모든 캐릭터의 기록을 켜거나 끕니다(물리 워커가 읽으므로 물리가 도는 동안 바꾸지 않는다). */
        void setEnabled( bool bEnabled );
        bool isEnabled() const;
        /** @brief @p character 의 최근 스텝(오래된 것부터)을 @p outListRecord 에 채웁니다(먼저 비운다). 적은 적이 없으면 비어 있다. */
        void collect( const CharacterControllerComponent& character, vector<MoveRecord>& outListRecord ) const;
        /** @brief 엔진 창구(`ICharacterMoveListener`)로 이 기록을 봅니다. 등록이 이것을 그 칸에 건다. */
        ICharacterMoveListener& getCharacterMoveListener() { return _characterMoveListener; }

    private:
        /** @brief 캐릭터 하나의 열쇠입니다(컴포넌트 핸들의 두 id — 해시는 버킷만 고르고 같은지는 두 값이 가린다). */
        struct CharacterKey
        {
            uint64 _objectID{ 0 };
            uint64 _componentID{ 0 };

            [[nodiscard]] uint64 computeHash() const { return Hash::compute<HashAlgorithm::Local>( _objectID, _componentID ); }
            [[nodiscard]] bool   operator==( const CharacterKey& other ) const { return _objectID == other._objectID && _componentID == other._componentID; }
        };

        /** @brief 엔진 창구 구현입니다. 다중 상속 대신 멤버로 건다(`VisualLoggerSubsystem` 과 같은 꼴). */
        class CharacterMoveListener final : public ICharacterMoveListener
        {
        public:
            explicit CharacterMoveListener( CharacterMoveHistorySubsystem& owner )
                : _owner{ owner }
            {
            }

            void onCharacterStep( const CharacterControllerComponent& character, const float3& stepVelocity, const PhysicsCharacterState3D& result ) override
            {
                if ( _owner.isEnabled() )
                    _owner.record( character, stepVelocity, result );
            }
            void onCharacterUnregistered( const CharacterControllerComponent& character ) override { _owner.removeCharacter( character ); } // 꺼져 있어도 남은 기록을 놓는다

        private:
            CharacterMoveHistorySubsystem& _owner;
        };

        static CharacterKey makeKey( const CharacterControllerComponent& character );
        /** @brief @p character 의 기록을 놓습니다(캐릭터가 오브젝트에서 떨어질 때 엔진 창구가 부른다). 적은 적이 없으면 아무것도 하지 않는다. */
        FUNCTION( TestCallable )
        void removeCharacter( const CharacterControllerComponent& character );
        /** @brief @p character 의 스텝 하나를 적습니다(엔진 창구가 켜졌을 때만 부른다). */
        FUNCTION( TestCallable )
        void record( const CharacterControllerComponent& character, const float3& stepVelocity, const PhysicsCharacterState3D& result );

    private:
        mutable mutex                                                                _mutex;
        unordered_map<CharacterKey, RingBuffer<MoveRecord, kCapacity>> _mapKeyToRing SW_GUARDED_BY( _mutex ); ///< 캐릭터마다 최근 스텝 고리
        CharacterMoveListener                                                        _characterMoveListener;

        SW_SUBSYSTEM_SLOT( CharacterMoveHistorySubsystem, Required, GameVisible );
    };
} // namespace sw
