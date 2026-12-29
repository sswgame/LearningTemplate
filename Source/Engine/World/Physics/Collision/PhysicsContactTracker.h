/**
 * @file PhysicsContactTracker.h
 * @brief 접촉과 트리거 이벤트(시작, 유지, 끝), 그리고 백엔드가 알리는 셰이프 쌍 단위 접촉을 바디 쌍 단위 이벤트로 바꾸는 추적기입니다.
 * @details 백엔드마다 알려 주는 것이 다르다. Jolt 는 서브 셰이프 쌍마다 추가, 유지, 제거를 여러 잡 스레드에서 알리고, Box2D 는 셰이프 쌍마다 시작과 끝만
 *          step 뒤에 준다. 추적기가 그 차이를 덮는다. 바디 쌍마다 닿은 셰이프 쌍의 수를 세어 0 에서 1 이 되면 시작, 1 에서 0 이 되면 끝, 계속 닿아 있으면
 *          step 마다 유지를 낸다(유니티의 Enter, Stay, Exit). 한 step 안에 닿았다 떨어진 쌍은 시작과 끝을 둘 다 낸다. 바디를 지우면
 *          그 바디의 쌍이 다음 이벤트 배치에서 끝난다(백엔드가 알리지 않아도 그렇다).
 *
 *          유지는 opt-in 이다(감사 S-1). 사용자 값 하나가 유지를 듣겠다고 올려야(`setStayListener`) 그 사용자 값이 낀 쌍만 유지를 낸다 — 언리얼
 *          `bNotifyRigidBodyCollision` · Godot `contact_monitor` 처럼 켠 바디만 알리고, 유니티처럼 듣는 쪽이 없으면 만들지 않는다. 바디가 아니라
 *          사용자 값(엔진은 오브젝트 id)에 거는 까닭은 바디를 다시 지어도(배율 · 타일 청크) 듣기가 따라가게 하려는 것이다. 백엔드는 유지 쌍의 값
 *          (Jolt 유지 충격량 어림 · Box2D 쌍 충격량)을 `isStayReported` 가 참인 쌍만 구한다 — 그래서 듣지 않는 쌍의 끝 점은 시작 때 점이다.
 *
 *          이벤트 순서는 결정적이다. 바디 쌍(작은 핸들이 A) 순이고, 한 쌍 안에서는 시작, 유지, 끝 순이다. 해시 테이블을 도는 순서에 의존하지 않는다.
 *          추적기는 잠그지 않는다. 여러 스레드에서 오는 백엔드 알림은 백엔드가 모아 두었다가 step 뒤에 한 스레드에서 넣는다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Physics/PhysicsBodyDesc.h"
#include "Engine/World/Physics/PhysicsBodyType.h"

namespace sw
{
    /**
     * @brief 접촉과 트리거 이벤트 하나입니다. A 의 핸들이 B 보다 작습니다. 법선은 A 에서 B 를 향합니다.
     * @details `_impulse` 는 접촉 충격량의 크기(뉴턴초)다. 시작은 부딪힌 충격(다가오던 상대 속도 × 유효 질량 × (1 + 반발). Jolt 는
     *          `EstimateCollisionResponse`, Box2D 는 부딪힘 이벤트)이고, 유지는 그 스텝의 접촉 충격량(가만히 쉬는 상자는 무게 × 스텝)이며, 끝은 0 이다.
     *          트리거가 낀 쌍은 0 이다. 파괴, 피해, 소리 세기가 이 값을 쓴다.
     *          두 셰이프의 표면 종류와 상대 속도도 싣는다(언리얼 Hit 이벤트의 PhysMaterial · 유니티 Collision.relativeVelocity 자리). 강체 반응(`SurfaceReactionSubsystem`)이 이것으로 반응 표를 고른다.
     *          두 백엔드가 같은 칸을 채운다. 표면은 시작 알림의 셰이프 재질이고, 속도는 스텝 뒤 바디 상태다.
     */
    template <typename TDimension>
    struct PhysicsContactEvent
    {
        using Vector = typename TDimension::Vector;

        PhysicsBodyHandle   _bodyA{};
        PhysicsBodyHandle   _bodyB{};
        uint64              _userDataA{ 0 };
        uint64              _userDataB{ 0 };
        Vector              _point{};                  ///< 대표 접촉점이다(월드). 끝 이벤트는 마지막으로 알려진 점이다.
        Vector              _normal{};                 ///< A 에서 B 쪽 법선(월드)
        Vector              _relativeVelocity{};       ///< 접점에서 B 의 속도 − A 의 속도(각속도 포함, m/s). 미끄러짐 속도다. 고체 시작 · 유지만 채운다
        Vector              _relativeLinearVelocity{}; ///< B 의 질량 중심 속도 − A 의 것(m/s). 구름 판정(접점은 서고 몸은 간다)에 쓴다. 고체 시작 · 유지만 채운다
        hashed_string       _surfaceA{};               ///< A 쪽 셰이프의 표면 종류(물리 재질 이름)
        hashed_string       _surfaceB{};               ///< B 쪽 셰이프의 표면 종류
        float32             _impulse{ 0.0f };          ///< 접촉 충격량 크기(뉴턴초)
        PhysicsContactPhase _phase{ PhysicsContactPhase::Begin };
        uint8               _bTriggerA{ SW_FALSE }; ///< A 가 트리거인지 나타낸다.
        uint8               _bTriggerB{ SW_FALSE }; ///< B 가 트리거인지 나타낸다.
        uint8               _bOverlap{ SW_FALSE };  ///< 막지 않는 겹침인지 나타낸다(어느 쪽이 트리거이거나 겹침 전용 바디 — `PhysicsBodyDesc::_bOverlapOnly`).

        /** @brief 막는 접촉이 아니라 감지(겹침)면 true 를 반환합니다. 받는 쪽은 `onOverlap*` 을 받습니다. */
        bool isOverlap() const { return _bOverlap == SW_TRUE; }
    };

    using PhysicsContactEvent3D = PhysicsContactEvent<PhysicsDimension3D>;
    using PhysicsContactEvent2D = PhysicsContactEvent<PhysicsDimension2D>;

    /** @brief 추적기가 바디 하나에 대해 기억하는 것입니다(바디가 사라진 뒤에도 끝 이벤트를 낼 수 있게). */
    struct PhysicsContactBody
    {
        PhysicsBodyHandle _body{};
        uint64            _userData{ 0 };
        bool              _bTrigger{ false };
        bool              _bOverlapOnly{ false }; ///< 막지 않는 겹침 전용 바디다(트리거가 아닌 센서, `PhysicsBodyDesc::_bOverlapOnly`).
        hashed_string     _surface{};             ///< 닿은 셰이프의 물리 재질 이름(= 표면 종류 이름, 셰이프 서술의 `_material`). 백엔드가 시작 알림에 채운다.
    };

    /** @brief 바디 쌍 하나의 열쇠입니다. 작은 핸들이 `_first` 다(사건의 A · B 차례와 같다). 접촉 추적 · 표면 반응 · 2D 쌍 충돌 끄기가 쓴다. */
    struct PhysicsBodyPairKey
    {
        uint64 _first{ 0 };
        uint64 _second{ 0 };

        /** @brief 두 바디의 열쇠입니다. 차례를 바꿔 불러도 같은 열쇠다. */
        static PhysicsBodyPairKey make( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB )
        {
            const bool bSwap = bodyB < bodyA;
            return PhysicsBodyPairKey{ bSwap ? bodyB.getPacked() : bodyA.getPacked(), bSwap ? bodyA.getPacked() : bodyB.getPacked() };
        }

        bool operator==( const PhysicsBodyPairKey& other ) const noexcept { return _first == other._first && _second == other._second; }
        /** @brief 정렬 컨테이너의 차례입니다(`_first` 다음 `_second`). */
        bool operator<( const PhysicsBodyPairKey& other ) const noexcept { return _first != other._first ? _first < other._first : _second < other._second; }
        /** @brief 해시 컨테이너 열쇠의 해시입니다(`DefaultHash` 가 부른다). */
        uint64 computeHash() const noexcept { return static_cast<uint64>( Hash::compute<HashAlgorithm::Local>( _first, _second ) ); }
    };

    /** @brief 셰이프 쌍 단위 알림을 바디 쌍 단위의 시작, 유지, 끝으로 바꿉니다. 파일 머리말을 참고하세요. */
    template <typename TDimension>
    class PhysicsContactTracker
    {
    public:
        using Vector = typename TDimension::Vector;
        using Event  = PhysicsContactEvent<TDimension>;

        PhysicsContactTracker()
            : _mapPair{}
            , _listRestartEnd{}
            , _uniqueStayUserData{}
            , _uniqueRemovedScratch{}
            , _bStayDirty{ SW_FALSE }
        {
        }

        /**
         * @brief 사용자 값 @p userData 가 낀 쌍의 유지를 낼지 정합니다(파일 머리말 — 유지는 opt-in). 이미 닿아 있는 쌍에도 다음 `refreshStayPairs` 부터 적용됩니다.
         * @note step 사이에만 부릅니다. 백엔드 잡 스레드가 step 동안 `isStayReported` 를 읽는다.
         */
        void setStayListener( uint64 userData, bool bListen )
        {
            const bool bChanged = bListen ? _uniqueStayUserData.insert( userData ).second : _uniqueStayUserData.erase( userData ) > 0;
            if ( bChanged )
                _bStayDirty = SW_TRUE;
        }

        /** @brief `setStayListener` 가 바꾼 듣기를 닿아 있는 쌍에 다시 적용합니다. 바뀐 것이 없으면 아무것도 하지 않습니다. step 앞(백엔드)과 `flushEvents` 이 부릅니다. */
        void refreshStayPairs()
        {
            if ( _bStayDirty == SW_FALSE )
                return;
            _bStayDirty = SW_FALSE;
            for ( auto& [key, state] : _mapPair )
            {
                state._bReportStay = isStayListener( state._first ) || isStayListener( state._second );
            }
        }

        /**
         * @brief 바디 쌍이 유지를 내는지 반환합니다. 모르는 쌍이면 false 입니다.
         * @note 백엔드 잡 스레드가 step 동안 함께 읽는다(Jolt `OnContactPersisted`) — 쓰기는 step 사이(`flush` · `flushEvents` · `refreshStayPairs`)에만 난다.
         */
        bool isStayReported( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB ) const
        {
            typename PairMap::const_iterator iter = _mapPair.find( PhysicsBodyPairKey::make( bodyA, bodyB ) );
            return iter != _mapPair.end() && iter->second._bReportStay;
        }

        /** @brief 셰이프 쌍 하나가 닿기 시작했습니다. @p normal 은 @p bodyA 에서 @p bodyB 쪽입니다. */
        void beginSubContact( const PhysicsContactBody& bodyA, const PhysicsContactBody& bodyB, const Vector& point, const Vector& normal, float32 impulse )
        {
            const bool bSwap = bodyB._body < bodyA._body;
            PairState& state = _mapPair[PhysicsBodyPairKey::make( bodyA._body, bodyB._body )];
            if ( state._bBodyRemoved )
            {
                // 지운 바디가 같은 step 간격 안에서 다시 켜져 닿았다 — 옛 접촉은 끝내고 새로 시작한다. 지운 표시가 남으면 이 쌍을 끝내고 잊어
                // 백엔드가 다시 알리지 않는 접촉을 영영 잃는다(감사 S-13).
                state._bBodyRemoved    = false;
                state._bRestarted      = state._bWasActive;
                state._subContactCount = 0;
                state._suspendedCount  = 0;
            }
            state._first            = bSwap ? bodyB : bodyA;
            state._second           = bSwap ? bodyA : bodyB;
            state._point            = point;
            state._normal           = bSwap ? -normal : normal;
            state._impulse          = state._impulse > impulse ? state._impulse : impulse;
            state._bTouchedThisStep = true;
            state._bReportStay      = isStayListener( state._first ) || isStayListener( state._second );
            if ( state._suspendedCount > 0 )
                --state._suspendedCount; // 잠들며 쉬던 셰이프 쌍이 깨어 다시 닿았다 — 같은 접촉이다
            ++state._subContactCount;
        }

        /** @brief 계속 닿아 있는 셰이프 쌍의 이번 step 값입니다. 모르는 쌍이면 무시합니다. */
        void persistSubContact( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB, const Vector& point, const Vector& normal, float32 impulse )
        {
            typename PairMap::iterator iter = _mapPair.find( PhysicsBodyPairKey::make( bodyA, bodyB ) );
            if ( iter == _mapPair.end() )
                return;
            PairState& state = iter->second;
            const bool bSwap = bodyB < bodyA;
            state._point     = point;
            state._normal    = bSwap ? -normal : normal;
            state._impulse   = state._impulse > impulse ? state._impulse : impulse;
        }

        /** @brief 셰이프 쌍 하나가 떨어졌습니다. 모르는 쌍(이미 끝낸 쌍)이면 무시합니다. */
        void endSubContact( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB ) { (void)releaseSubContact( bodyA, bodyB ); }

        /**
         * @brief 셰이프 쌍 하나가 잠들어 백엔드가 알림을 멈췄습니다(Jolt 는 바디가 잠들면 그 접촉마다 제거를 알린다). 쌍은 끝나지 않고 쉽니다.
         * @details 쉬는 셰이프 쌍은 닿아 있는 것으로 센다 — 끝 · 시작을 내지 않고, 셰이프 쌍이 모두 쉬면 유지도 내지 않는다(유니티 · 언리얼도 잠든 바디의 접촉을
         *          끝내지 않는다). 깨어 다시 닿으면 `beginSubContact` 가 쉼을 접촉으로 돌리고, 깨었는데 닿지 않은 것은 `resumeSubContacts` 가 지운다.
         */
        void suspendSubContact( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB )
        {
            PairState* pState = releaseSubContact( bodyA, bodyB );
            if ( pState != nullptr )
                ++pState->_suspendedCount;
        }

        /**
         * @brief 쉬는 셰이프 쌍이 있는 바디 쌍 가운데 @p isAsleep( first, second ) 가 거짓인(깨어난) 쌍의 쉼을 지웁니다 — 깨어 다시 닿은 것은 이번 step 의
         *        알림이 이미 접촉으로 돌렸으니, 남은 쉼은 깨어 보니 떨어진 것이다. 백엔드가 이번 step 의 알림을 넣은 뒤 `flushEvents` 앞에서 부릅니다.
         */
        template <typename TPredicate>
        void resumeSubContacts( const TPredicate& isAsleep )
        {
            for ( auto& [key, state] : _mapPair )
            {
                if ( state._suspendedCount > 0 && isAsleep( state._first._body, state._second._body ) == false )
                    state._suspendedCount = 0;
            }
        }

        /** @brief 바디들이 사라졌습니다. 그 바디가 낀 쌍은 다음 `flushEvents` 에서 끝납니다. 한 번 훑습니다(대량 파괴에 바디마다 훑지 않는다). */
        void removeBodies( span<const PhysicsBodyHandle> listBody )
        {
            if ( listBody.empty() || _mapPair.empty() )
                return;
            // 집합은 멤버 스크래치라 용량을 다시 쓴다(바디 하나짜리 호출도 할당하지 않고, 바디 수에 따른 갈래도 없다).
            _uniqueRemovedScratch.clear();
            for ( const PhysicsBodyHandle& body : listBody )
            {
                _uniqueRemovedScratch.insert( body.getPacked() );
            }
            for ( auto& [key, state] : _mapPair )
            {
                const bool bFirstGone  = ContainerUtil::contains( _uniqueRemovedScratch, state._first._body.getPacked() );
                const bool bSecondGone = ContainerUtil::contains( _uniqueRemovedScratch, state._second._body.getPacked() );
                if ( bFirstGone || bSecondGone )
                {
                    state._subContactCount = 0;
                    state._suspendedCount  = 0;
                    state._bBodyRemoved    = true;
                }
            }
        }

        /**
         * @brief 바디 @p body 의 셰이프를 갈았습니다(`setBodyShape`) — 그 바디가 낀 쌍의 셰이프 쌍 수를 0 으로 돌리고 쌍은 남깁니다.
         * @details 새 셰이프가 다음 step 에 다시 닿으면 쌍은 이어지고(끝 · 시작 없음), 닿지 않으면 그 `flushEvents` 에서 끝난다. 백엔드는 옛 셰이프의 끝 알림을
         *          버려야 한다(Box2D 는 셰이프 → 바디 표에서 먼저 뺀다). 셰이프 쌍 수를 백엔드가 스스로 맞추는 Jolt(바디 id 가 그대로라 옛 쌍의 제거와 새 쌍의
         *          추가가 짝을 이룬다)는 부르지 않는다.
         */
        void resetSubContacts( PhysicsBodyHandle body )
        {
            for ( auto& [key, state] : _mapPair )
            {
                if ( state._first._body == body || state._second._body == body )
                {
                    state._subContactCount = 0;
                    state._suspendedCount  = 0;
                }
            }
        }

        /** @brief 위와 같고 유지를 거릅니다. */
        template <typename TPredicate>
        void flushEvents( vector<Event>& outListEvent, const TPredicate& isStepped )
        {
            const size_t firstNew = outListEvent.size();
            _listRestartEnd.clear();
            refreshStayPairs();
            for ( typename PairMap::iterator iter = _mapPair.begin(); iter != _mapPair.end(); )
            {
                PairState& state        = iter->second;
                const bool bActive      = ( state._subContactCount > 0 || state._suspendedCount > 0 ) && state._bBodyRemoved == false;
                const bool bStillActive = state._bWasActive && bActive;
                if ( bStillActive && state._bRestarted )
                {
                    _listRestartEnd.push_back( makeEvent( state, PhysicsContactPhase::End ) ); // 옛 생애의 끝 — 아래 정렬 묶음 앞에 둔다
                    outListEvent.push_back( makeEvent( state, PhysicsContactPhase::Begin ) );
                }
                else if ( state._bWasActive && bActive )
                {
                    const bool bHeld = state._bReportStay && state._subContactCount > 0; // 모두 쉬는(잠든) 쌍은 유지를 내지 않는다
                    if ( bHeld && isStepped( state._first._body, state._second._body ) )
                        outListEvent.push_back( makeEvent( state, PhysicsContactPhase::Stay ) );
                }
                else if ( state._bWasActive == false && bActive )
                {
                    outListEvent.push_back( makeEvent( state, PhysicsContactPhase::Begin ) );
                }
                else if ( state._bWasActive && bActive == false )
                {
                    outListEvent.push_back( makeEvent( state, PhysicsContactPhase::End ) );
                }
                else if ( state._bTouchedThisStep )
                {
                    // 한 step 안에 닿았다 떨어졌다. 시작과 끝을 둘 다 낸다(빠른 공이 트리거를 스치고 지나간 경우).
                    outListEvent.push_back( makeEvent( state, PhysicsContactPhase::Begin ) );
                    outListEvent.push_back( makeEvent( state, PhysicsContactPhase::End ) );
                }
                if ( bActive == false )
                {
                    iter = _mapPair.erase( iter );
                    continue;
                }
                state._bWasActive       = true;
                state._bTouchedThisStep = false;
                state._bRestarted       = false;
                state._impulse          = 0.0f;
                ++iter;
            }
            VectorUtil::sortRange( outListEvent.begin() + static_cast<std::ptrdiff_t>( firstNew ), outListEvent.end(), &isEarlierEvent );
            // 재시작한 쌍의 끝은 이번 step 의 어떤 이벤트보다 앞선다 — 정렬(쌍 · 단계 순)에 넣으면 같은 쌍의 새 시작 뒤로 간다.
            VectorUtil::sort( _listRestartEnd, &isEarlierEvent );
            outListEvent.insert( outListEvent.begin() + static_cast<std::ptrdiff_t>( firstNew ), _listRestartEnd.begin(), _listRestartEnd.end() );
        }

        /** @brief 모든 쌍을 잊습니다(끝 이벤트 없이). */
        void clear() { _mapPair.clear(); }

        /** @brief `collectSavedPairs` 의 바디 자리 찾기가 짝 표에 없는 바디에 돌려주는 값입니다. */
        static constexpr uint32 kNoBodyIndex = ~0u;

        /** @brief 시뮬레이션 상태에 싣는 쌍의 바디 하나입니다. 핸들 · 사용자 값 대신 짝 표 자리를 든다(다시 지은 씬은 핸들이 다르다). */
        struct SavedBody
        {
            uint32        _index{ 0 };
            bool          _bTrigger{ false };
            bool          _bOverlapOnly{ false };
            hashed_string _surface{};
        };
        /**
         * @brief 시뮬레이션 상태에 싣는 닿은 쌍 하나입니다. step 사이에는 충격량이 0 이고 이번 step 깃발이 내려가 있어 셰이프 쌍 수 · 마지막 점과 법선 · 바디 정보만 든다.
         * @details 바이트 코덱은 백엔드의 상태 값 형식이 맡는다(`JoltPhysicsScene::SavedSimulationState`). 이 헤더는 물리 씬 헤더가 모두 끌어 `StateIO.h` 를 include 하지 않는다.
         */
        struct SavedPair
        {
            SavedBody _first{};
            SavedBody _second{};
            Vector    _point{};
            Vector    _normal{};
            int32     _subContactCount{ 0 };
            int32     _suspendedCount{ 0 };
        };

        /**
         * @brief 닿아 있는 쌍을 @p outListPair 에 채웁니다(비우고 채운다). 되돌린 뒤 이어지는 접촉이 시작으로 다시 나오지 않고, 떨어지면 끝이 나오게 한다.
         * @details 바디는 @p findBodyIndex( handle ) 이 준 짝 표 자리(uint32)로 적는다. 자리가 없는(`kNoBodyIndex`) 바디가 낀 쌍과 지운 바디의 쌍은 뺀다.
         *          되돌린 씬에는 그 바디가 없다. step 사이에만 부른다. 쌍은 (자리, 자리) 순이라 같은 상태면 같은 목록이다.
         */
        template <typename TFindBodyIndex>
        void collectSavedPairs( vector<SavedPair>& outListPair, const TFindBodyIndex& findBodyIndex ) const
        {
            outListPair.clear();
            outListPair.reserve( _mapPair.size() );
            for ( const auto& [key, state] : _mapPair )
            {
                const uint32 first        = findBodyIndex( state._first._body );
                const uint32 second       = findBodyIndex( state._second._body );
                const bool   bBothIndexed = first != kNoBodyIndex && second != kNoBodyIndex;
                if ( state._bBodyRemoved || bBothIndexed == false )
                    continue;
                SavedPair pair;
                pair._first           = SavedBody{ first, state._first._bTrigger, state._first._bOverlapOnly, state._first._surface };
                pair._second          = SavedBody{ second, state._second._bTrigger, state._second._bOverlapOnly, state._second._surface };
                pair._point           = state._point;
                pair._normal          = state._normal;
                pair._subContactCount = state._subContactCount;
                pair._suspendedCount  = state._suspendedCount;
                outListPair.push_back( pair );
            }
            VectorUtil::sort( outListPair, []( const SavedPair& lhs, const SavedPair& rhs )
            { return lhs._first._index != rhs._first._index ? lhs._first._index < rhs._first._index : lhs._second._index < rhs._second._index; } );
        }

        /**
         * @brief `collectSavedPairs` 가 낸 쌍으로 추적기를 다시 채웁니다(있던 쌍은 버린다). 쌍마다 지난 step 에 닿아 있던 것으로 이어져 다음 step 에 시작을 내지 않습니다.
         * @param resolveBody `bool( uint32 index, PhysicsContactBody& inoutBody )`. 짝 표 자리의 지금 핸들 · 사용자 값을 채우고, 없는 자리면 false 다.
         * @return 없는 자리 · 셰이프 쌍 수가 틀린 쌍(음수, 합 0) · 겹친 쌍이 있으면 false 이고 추적기는 빈 채입니다(까닭은 부르는 쪽이 남긴다).
         */
        template <typename TResolveBody>
        [[nodiscard]] bool restoreSavedPairs( const vector<SavedPair>& listPair, const TResolveBody& resolveBody )
        {
            _mapPair.clear();
            for ( const SavedPair& pair : listPair )
            {
                PhysicsContactBody first;
                PhysicsContactBody second;
                const bool         bResolved      = tryResolveSavedBody( pair._first, resolveBody, first ) && tryResolveSavedBody( pair._second, resolveBody, second );
                const bool         bCountsInvalid = pair._subContactCount < 0 || pair._suspendedCount < 0 || pair._subContactCount + pair._suspendedCount == 0;
                if ( bResolved == false || bCountsInvalid )
                    break;
                // A · B 는 지금 씬의 핸들 차례로 다시 정한다. 다시 지은 씬은 핸들 크기 차례가 뜰 때와 다를 수 있다.
                const bool bSwap       = second._body < first._body;
                PairState& state       = _mapPair[PhysicsBodyPairKey::make( first._body, second._body )];
                state._first           = bSwap ? second : first;
                state._second          = bSwap ? first : second;
                state._point           = pair._point;
                state._normal          = bSwap ? -pair._normal : pair._normal;
                state._subContactCount = pair._subContactCount;
                state._suspendedCount  = pair._suspendedCount;
                state._bWasActive      = true;
                state._bReportStay     = isStayListener( state._first ) || isStayListener( state._second );
            }
            if ( _mapPair.size() != listPair.size() )
            {
                _mapPair.clear();
                return false;
            }
            return true;
        }

    private:
        friend struct PhysicsContactTrackerTestAccess; ///< 테스트만 비공개 멤버를 본다

        template <typename TResolveBody>
        static bool tryResolveSavedBody( const SavedBody& saved, const TResolveBody& resolveBody, PhysicsContactBody& outBody )
        {
            outBody._surface      = saved._surface;
            outBody._bTrigger     = saved._bTrigger;
            outBody._bOverlapOnly = saved._bOverlapOnly;
            return resolveBody( saved._index, outBody );
        }

        struct PairState
        {
            PhysicsContactBody _first{};
            PhysicsContactBody _second{};
            Vector             _point{};
            Vector             _normal{};
            float32            _impulse{ 0.0f };
            int32              _subContactCount{ 0 };
            int32              _suspendedCount{ 0 };       ///< 잠들어 백엔드가 알림을 멈춘 셰이프 쌍 수(`suspendSubContact`) — 닿아 있는 것으로 센다
            bool               _bWasActive{ false };       ///< 지난 step 끝에 닿아 있었는지 나타낸다.
            bool               _bTouchedThisStep{ false }; ///< 이번 step 에 새로 닿은 셰이프 쌍이 있었는지 나타낸다.
            bool               _bRestarted{ false };       ///< 지운 바디가 같은 간격 안에서 다시 닿았다 — 끝과 시작을 함께 낸다.
            bool               _bReportStay{ false };      ///< 어느 쪽 사용자 값이 유지를 듣는다(`setStayListener`).
            bool               _bBodyRemoved{ false };
        };

        using PairMap = unordered_map<PhysicsBodyPairKey, PairState>;

        /** @brief 쌍의 닿은 셰이프 쌍 수를 하나 줄이고 그 쌍을 돌려줍니다. 모르는 쌍이거나 닿은 셰이프 쌍이 없으면 nullptr 입니다. */
        PairState* releaseSubContact( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB )
        {
            typename PairMap::iterator iter = _mapPair.find( PhysicsBodyPairKey::make( bodyA, bodyB ) );
            if ( iter == _mapPair.end() || iter->second._subContactCount <= 0 )
                return nullptr;
            --iter->second._subContactCount;
            return &iter->second;
        }

        bool isStayListener( const PhysicsContactBody& body ) const { return ContainerUtil::contains( _uniqueStayUserData, body._userData ); }

        static Event makeEvent( const PairState& state, PhysicsContactPhase phase )
        {
            Event event;
            event._bodyA      = state._first._body;
            event._bodyB      = state._second._body;
            event._userDataA  = state._first._userData;
            event._userDataB  = state._second._userData;
            event._surfaceA   = state._first._surface;
            event._surfaceB   = state._second._surface;
            event._point      = state._point;
            event._normal     = state._normal;
            event._phase      = phase;
            event._bTriggerA  = state._first._bTrigger ? SW_TRUE : SW_FALSE;
            event._bTriggerB  = state._second._bTrigger ? SW_TRUE : SW_FALSE;
            const bool bSolid = state._first._bTrigger == false && state._second._bTrigger == false && state._first._bOverlapOnly == false &&
                                state._second._bOverlapOnly == false;
            event._bOverlap   = bSolid ? SW_FALSE : SW_TRUE;
            event._impulse    = ( bSolid && phase != PhysicsContactPhase::End ) ? state._impulse : 0.0f;
            return event;
        }

        static bool isEarlierEvent( const Event& lhs, const Event& rhs )
        {
            if ( lhs._bodyA != rhs._bodyA )
                return lhs._bodyA < rhs._bodyA;
            if ( lhs._bodyB != rhs._bodyB )
                return lhs._bodyB < rhs._bodyB;
            return static_cast<uint8>( lhs._phase ) < static_cast<uint8>( rhs._phase );
        }

        /**
         * @brief 이번 step 의 이벤트를 @p outListEvent 끝에 붙입니다. 끝난 쌍은 잊습니다.
         * @details 유지는 @p isStepped( first, second ) 가 참인 쌍만 냅니다 — 일부만 흐른 걸음에서 서 있던 쌍은 걸음을 지나지 않았습니다(`IPhysicsScene::beginPartialStep`).
         */
        void flushEvents( vector<Event>& outListEvent )
        {
            flushEvents( outListEvent, []( PhysicsBodyHandle /*first*/, PhysicsBodyHandle /*second*/ )
            { return true; } );
        }

        /** @brief 지금 닿아 있다고 아는 바디 쌍의 수입니다. */
        uint32 getActivePairCount() const { return static_cast<uint32>( _mapPair.size() ); }

    private:
        PairMap               _mapPair;
        vector<Event>         _listRestartEnd;       ///< `flushEvents` 스크래치 — 재시작한 쌍의 옛 끝(용량을 다시 쓴다)
        unordered_set<uint64> _uniqueStayUserData;   ///< 유지를 듣는 사용자 값(`setStayListener`)
        unordered_set<uint64> _uniqueRemovedScratch; ///< `removeBodies` 스크래치(용량을 다시 쓴다)
        uint8                 _bStayDirty : 1;       ///< 듣기가 바뀌어 닿은 쌍에 다시 적용해야 한다(`refreshStayPairs`)
    };
} // namespace sw
