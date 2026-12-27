/**
 * @file ScopedMovingPlatformPose.h
 * @brief 네트 걸음 동안 틱 함수 바닥(`InterpToMovementComponent`)의 물리 바디를 그 명령의 틱 자세에 두는 장치입니다.
 * @details 한 프레임에 명령이 여럿이거나 되감아 다시 돌리면 바닥은 명령마다 다른 자세여야 한다 — 프레임에 한 번 옮기는 바닥은 둘째 명령부터 서버 · 예측이 갈린다.
 *          걸음 앞에는 바디를 앞 틱의 자세에 두고 이 틱까지 가는 속도(직선 · 각)를 준다 — 캐릭터 이동이 디딘 바디의 속도를 실어 나르므로(`moveCharacter`) 탄 채로 같은 만큼 가고,
 *          떠나면 그 속도가 관성으로 남는다. 걸음 뒤에는 바디를 이 틱의 자세에 두어 접촉이 새 자리를 본다. 물리 질의는 옮긴 자세를 바로 본다(Jolt `SetPositionAndRotation` 이
 *          브로드페이즈 경계를 함께 고친다). 사라질 때 모든 바디의 자세 · 속도를 되돌려 물리 프레임(트랜스폼을 따라가는 `moveKinematic`)은 이 장치를 모른다.
 *          언리얼 CharacterMovement 의 `MovementBase`(서버 · 클라이언트가 같은 시각의 바닥 위에서 움직임을 푼다) · 물리 예측 무버 자리다(기억에 의존).
 *          명령의 바닥 틱 차이(`MovingPlatformTickOffset`)와 폰이 디딘 바닥 자리(`PawnBasedPosition`)도 이 헤더에 둔다 — 네트 폰이 셋을 함께 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/World/Physics/IPhysicsSceneFwd.h"
#include "Engine/World/Physics/PhysicsBodyType.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class InterpToMovementComponent;

    /**
     * @brief 입력 틱에서 그 명령을 풀 바닥(서버) 틱을 내는 차이입니다 — 서버가 정해 소유자 상태로 보내고 예측이 그대로 씁니다. 클라이언트가 고르지 못한다.
     * @details 서버 폰 칸(`ServerPawnSlot`) · 소유자 상태(와이어) · 클라이언트 컴포넌트가 이 값 하나를 그대로 옮긴다. 모르면 차이는 늘 0 이다(`reset`).
     */
    REFLECT()
    struct SW_GAME_API MovingPlatformTickOffset
    {
        REFLECT_BODY();

        /** @brief 다시 맞추는 어긋남(틱)입니다 — 흔들림에 몰려 온 입력은 이 안이라 차이를 그대로 두고, 시계가 벌어졌을 때만 옮긴다. */
        static constexpr int64 kMaxDrift = 8;

        PROPERTY( Replicated )
        int32 _offset{ 0 }; ///< 바닥 틱 − 입력 틱

        PROPERTY( Replicated, Min = 0, Max = 1 )
        uint8 _bKnown{ SW_FALSE }; ///< 서버가 차이를 정했다(아니면 바닥을 놓지 않는다)

        bool isKnown() const { return _bKnown == SW_TRUE; }
        /** @brief 모르는 상태로 되돌립니다. 차이도 0 이라 차이를 그대로 더하는 곳(그리기 시각)이 앞 서버의 차이를 쓰지 않는다. */
        void reset() { *this = MovingPlatformTickOffset{}; }
        /**
         * @brief 서버가 이 입력 틱에 쓸 차이로 고칩니다 — 지금 차이가 @p serverTick 과 `kMaxDrift` 안이면 그대로입니다(명령마다 바닥이 한 틱씩 간다).
         * @return 고친 뒤 @p inputTick 의 바닥 틱입니다(고치면 늘 정해진다).
         */
        int64 update( uint32 serverTick, uint32 inputTick );
        /** @brief 입력 틱 @p inputTick 의 바닥 틱입니다. 아직 모르면 없음입니다. */
        [[nodiscard]] optional<int64> findTick( uint32 inputTick ) const;
        /**
         * @brief 바닥 틱 @p floorTick(걸음 번호, 소수면 두 걸음 사이)의 바닥 시각(초)입니다. 걸음 하나는 서버 틱 @p stride 개(`NetClock::computeStride`)입니다.
         * @details 바닥 서브틱(`InterpToMovementComponent`)은 서버 틱 × `NetClock::kTickStep` 으로 자리를 낸다. 걸음 간격 데이터(초)를 곱하면 그 자리와 조금씩 벌어진다.
         */
        [[nodiscard]] static float64 toSeconds( float64 floorTick, uint32 stride );
    };

    /**
     * @struct PawnBasedPosition
     * @brief 폰이 디딘 움직이는 바닥의 번호(0 이면 바닥 밖)와 그 바닥 기준 자리입니다. 번호가 0 이면 자리는 뜻이 없다. 네트 폰(허브 폰 · 사격장 몸)이 자기 폰과 남의 폰 모습에 쓴다.
     * @details 바닥 자세(허브는 회전, 사격장은 Y 둘레 각)와 번호를 정하는 법은 게임마다 달라 그 계산은 컴포넌트에 남는다. 감시 값 이름(`Hub.PawnFloor*` · `Shooter.Floor*`)도
     *          컴포넌트의 `FUNCTION( Watch )` 에 남고, 몸통만 이 형식을 부른다.
     */
    struct PawnBasedPosition
    {
        float3 _localPosition{};
        uint8  _number{ 0 };

        int32             getNumber() const { return static_cast<int32>( _number ); }
        optional<float32> findX() const { return _number != 0 ? optional<float32>( _localPosition._x ) : nullopt; }
        optional<float32> findZ() const { return _number != 0 ? optional<float32>( _localPosition._z ) : nullopt; }

        /** @brief 남의 폰 목록 @p listRemote(`_floor` 칸이 있는 항목)에서 바닥 위에 보이는 첫 항목의 자리입니다. 없으면 바닥 밖입니다. */
        template <typename TRemote>
        static PawnBasedPosition findFirstRider( const vector<TRemote>& listRemote )
        {
            for ( const TRemote& remote : listRemote )
            {
                if ( remote._floor._number != 0 )
                    return remote._floor;
            }
            return PawnBasedPosition{};
        }
    };

    /**
     * @class ScopedMovingPlatformPose
     * @brief 게임 스레드, 틱 밖(물리 스텝 밖)의 한 블록에서만 씁니다.
     */
    class SW_GAME_API ScopedMovingPlatformPose
    {
    public:
        /** @brief @p manager 의 씬에서 키네마틱 강체를 가진 틱 함수 바닥을 모두 잡고 지금 자세 · 속도를 기억합니다. 바닥 시각은 `MovingPlatformTickOffset::toSeconds( 틱, @p stride )` 입니다. */
        ScopedMovingPlatformPose( GameObjectManager& manager, uint32 stride );
        /** @brief 잡은 바디의 자세 · 속도를 되돌립니다. */
        ~ScopedMovingPlatformPose();

        ScopedMovingPlatformPose( const ScopedMovingPlatformPose& )            = delete;
        ScopedMovingPlatformPose& operator=( const ScopedMovingPlatformPose& ) = delete;

        /**
         * @brief 틱 @p tick 의 명령을 풀기 전입니다 — 바디를 @p fromTick(앞 명령의 바닥 틱, 보통 tick − 1) 자세에 두고 이 틱까지의 속도를 줍니다.
         * @details 서버가 차이를 다시 맞추면(`MovingPlatformTickOffset::kMaxDrift` 초과) 두 명령의 바닥 틱이 한 틱보다 멀다. 그때도 앞 자세에서 실어야 디딘 몸이 바닥 위에서 미끄러지지 않는다.
         */
        void beginTick( int64 fromTick, int64 tick );
        /** @brief 틱 @p tick 의 명령을 푼 뒤입니다 — 바디를 이 틱의 자세에 둡니다. */
        void endTick( int64 tick );

    private:
        struct Floor
        {
            const InterpToMovementComponent* _pFloor{ nullptr };
            PhysicsBodyHandle                _body{};
            float3                           _savedPosition{};
            quaternion                       _savedRotation{};
            float3                           _savedLinearVelocity{};
            float3                           _savedAngularVelocity{};
        };

        void place( const Floor& floor, int64 tick ) const;

    private:
        vector<Floor>    _listFloor;
        IPhysicsScene3D* _pScene;
        float64          _stepSeconds;
    };
} // namespace sw
