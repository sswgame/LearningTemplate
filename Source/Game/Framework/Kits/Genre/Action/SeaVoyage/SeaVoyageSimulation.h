/**
 * @file SeaVoyageSimulation.h
 * @brief 항해 한 판의 규칙입니다 — 선체 칸 피해 · 침수 · 침몰, 선원의 일 배정, 현측 함포, 승선 전투, 갑판 걷기, 해도 · 정박, 잠수, 항적.
 * @details 배를 움직이지 않는다. 자세(위치 · 선수 방향 · 속력)는 물리 배(`BoatComponent`)에서 받고, 침수는 칸 번호 = 폰툰 번호로 돌려준다.
 *          갑판 위의 사람은 **배 로컬 좌표**(x 우현 +, y 선수 +)로만 둔다 — 배가 돌고 흔들려도 같은 자리고, 저장 · 복제도 이 좌표를 싣는다
 *          (언리얼 `MovementBase` 상대 좌표 복제 자리). 월드 자리는 `toWorld` 가 낼 뿐이다. 난수를 쓰지 않는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct SeaVoyageSnapshot;

    /** @brief 배의 자세입니다(수평면, x · z). */
    REFLECT()
    struct SeaPose
    {
        REFLECT_BODY();

        PROPERTY()
        float2 _position{};
        PROPERTY()
        float2 _forward{ 0.0f, 1.0f };
        PROPERTY()
        float32 _speed{ 0.0f };
    };

    /** @brief 갑판 위의 사람입니다(배 로컬 좌표). */
    REFLECT()
    struct SeaFighter
    {
        REFLECT_BODY();

        PROPERTY()
        float2 _deck{};
        PROPERTY()
        float2 _velocity{}; ///< 갑판 로컬 걷는 속도(m/s). 배가 달리는 속도는 들지 않아 애니메이션이 이 값을 쓴다
        PROPERTY()
        float2 _facing{ 0.0f, 1.0f }; ///< 갑판 로컬 바라보는 쪽
        PROPERTY()
        float32 _health{ 0.0f };
    };

    /** @brief 선원이 지금 맡은 일의 인원입니다. */
    struct SeaCrewTasks
    {
        int32 _repair{ 0 };
        int32 _bail{ 0 };
        int32 _gun{ 0 };
        int32 _fight{ 0 };
    };

    /** @brief 날아가는 포탄입니다. 떨어질 때 겨눈 자리에 배가 있으면 맞는다(피할 수 있다). 표적 · 칸 번호의 범위는 읽은 뒤 `SeaVoyageSimulation::acceptReadState` 가 본다. */
    REFLECT()
    struct SeaBall
    {
        REFLECT_BODY();

        PROPERTY()
        float2 _from{};
        PROPERTY()
        float2 _to{};
        PROPERTY( Min = 0 )
        float32 _time{ 0.0f };
        PROPERTY( Min = 0 )
        float32 _flightTime{ 0.0f };
        PROPERTY( Min = 0 )
        float32 _damage{ 0.0f };
        PROPERTY()
        int32 _target{ 0 };
        PROPERTY()
        int32 _section{ 0 };
    };

    /** @brief 배가 지나간 자리입니다(항적 · 물거품). 나이가 수명을 넘으면 사라진다. */
    REFLECT()
    struct SeaWakePoint
    {
        REFLECT_BODY();

        PROPERTY()
        float2 _position{};
        PROPERTY( Min = 0 )
        float32 _age{ 0.0f };
    };

    /** @brief 이번 걸음의 플레이어 명령입니다. */
    struct SeaVoyageCommand
    {
        float2 _move;         ///< 갑판 로컬 걷기(길이 1 이하)
        uint8  _bAttack  : 1; ///< 이번 걸음에 칼을 휘두른다
        uint8  _bFire    : 1; ///< 겨눠지는 현측을 쏜다
        uint8  _bDock    : 1; ///< 항구에 정박한다
        uint8  _bDive    : 1; ///< 잠수하거나 올라온다
        uint8  _bFish    : 1; ///< 낚싯줄을 던지거나 챈다
        uint8  _bUpgrade : 1; ///< 항구에서 다음 강화를 산다

        SeaVoyageCommand()
            : _move{}
            , _bAttack{ SW_FALSE }
            , _bFire{ SW_FALSE }
            , _bDock{ SW_FALSE }
            , _bDive{ SW_FALSE }
            , _bFish{ SW_FALSE }
            , _bUpgrade{ SW_FALSE }
        {
        }
    };

    /** @brief 배 한 척의 판 상태입니다. 정의(`_pDef`)는 `initialize` 가 묶고, 걸음마다 다시 셈하는 값(`_tasks`)과 산 강화 수에서 나오는 값은 싣지 않는다. */
    REFLECT()
    struct SW_KIT_API SeaShip
    {
        REFLECT_BODY();

        static constexpr uint32 kSectionCount   = 6; ///< 선체 칸 = 폰툰: [선수 우, 선수 좌, 중앙 우, 중앙 좌, 선미 우, 선미 좌]
        static constexpr uint32 kBroadsideCount = 2; ///< [우현, 좌현]

        const SeaShipDef* _pDef{ nullptr };
        PROPERTY( RuntimeState )
        SeaPose _pose{};
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        float32 _arrDamage[kSectionCount]{};
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        float32 _arrWater[kSectionCount]{};
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        float32 _arrReload[kBroadsideCount]{}; ///< 남은 재장전(0..1)
        PROPERTY( RuntimeState )
        vector<SeaFighter> _listCrew{}; ///< 선원(쓰러지면 뺀다)
        PROPERTY( Transient )
        SeaCrewTasks _tasks{}; ///< 걸음의 첫머리(`stepShip`)가 다시 나눈다
        PROPERTY( RuntimeState )
        vector<SeaWakePoint> _listWake{};
        PROPERTY( RuntimeState, Min = -1, Max = 1 )
        float32 _rudder{ 0.0f }; ///< 조타 AI 가 낸 키(-1..1)
        PROPERTY( RuntimeState, Min = -1, Max = 1 )
        float32 _throttle{ 0.0f }; ///< 조타 AI 가 낸 추력(-1..1). 다음 걸음이 여울에서 빼던 중인지 읽는다
        PROPERTY( Transient )
        float32 _damageBonus{ 0.0f }; ///< 항구에서 산 함포 강화(포탄 피해에 더한다). 아래 둘과 함께 산 강화 수에서 나온다(`applyUpgrades`)
        PROPERTY( Transient )
        float32 _leakScale{ 1.0f }; ///< 항구에서 산 선체 강화(새는 속도의 배율)
        PROPERTY( Transient )
        int32 _crewBonus{ 0 }; ///< 항구에서 고용한 선원

        float32 computeFlood() const;
        float32 computeHull() const; ///< 남은 선체(1 = 온전)
        bool    isSunk() const;
    };

    /**
     * @class SeaVoyageSimulation
     * @brief 파일 머리말 참고. 배 0 이 플레이어, 1 이 적이다.
     * @details 판 상태는 상태 칸(`PROPERTY( RuntimeState )`)이라 디렉터의 저장 · 리플레이에 실린다. 카탈로그에서 온 것(배 정의 · 지점 · 섬 · 강화 목록)은 `initialize` 가 묶고 싣지 않으므로,
     *          읽는 쪽은 같은 카탈로그로 연 판에 읽은 뒤 `acceptReadState` 로 맞는지 본다.
     */
    REFLECT()
    class SW_KIT_API SeaVoyageSimulation
    {
    public:
        REFLECT_BODY();

        static constexpr int32    kPlayerShip   = 0;
        static constexpr int32    kEnemyShip    = 1;
        static constexpr float32  kBoardRange   = 7.0f;  ///< 이 안이고 서로 느리면 갈고리를 건다(m)
        static constexpr float32  kBoardSpeed   = 2.5f;  ///< 승선할 수 있는 두 배의 속력 차 상한(m/s)
        static constexpr float32  kBroadsideCos = 0.82f; ///< 현측에서 약 35 도 안을 쏜다
        static constexpr float32  kWalkSpeed    = 2.0f;  ///< 갑판 걷기(m/s)
        static constexpr float32  kMeleeRange   = 1.0f;
        static constexpr float32  kPlayerHealth = 100.0f;
        static constexpr float32  kPlayerStrike = 12.0f; ///< 플레이어 칼질 한 번의 피해
        static constexpr Duration kStrikeTime   = Duration::fromMilliseconds( 600 );
        static constexpr float32  kRodeDepth    = 10.0f; ///< 닻줄이 닿는 수심(m)
        static constexpr float32  kDockSpeed    = 0.8f;  ///< 정박 · 잠수할 수 있는 속력 상한(m/s)
        static constexpr Duration kBreathTime   = Duration::fromSeconds( 20 );
        static constexpr float32  kDiveSpeed    = 1.0f; ///< 내려가는 속력(m/s)
        static constexpr float32  kWakeSpacing  = 1.5f;
        static constexpr Duration kWakeLife     = Duration::fromSeconds( 6 );
        static constexpr float32  kOpenDepth    = 30.0f; ///< 섬에서 먼 바다의 수심(m)
        static constexpr Duration kBiteDelay    = Duration::fromSeconds( 3 );
        static constexpr Duration kBiteWindow   = Duration::fromMilliseconds( 1500 ); ///< 입질 뒤 챌 수 있는 시간

        static constexpr int32 kNone = -1; ///< 겨누는 현 · 지점이 없다

        /** @brief 두 배와 해도를 놓습니다. 선원은 갑판에 고르게 선다. 보물과 강화 값은 @p currency 로 주고받는다. */
        void initialize( const SeaShipDef& playerShip, const SeaShipDef& enemyShip, const hashed_string& currency, const vector<SeaSiteDef>& listSite, const vector<SeaIslandDef>& listIsland = {},
                         const vector<SeaUpgradeDef>& listUpgrade = {} );
        /** @brief 지금 판의 상태를 와이어 형식으로 냅니다(호스트). */
        void makeSnapshot( SeaVoyageSnapshot& outSnapshot ) const;
        /**
         * @brief 호스트가 보낸 상태를 덮어씁니다(클라이언트). 두 배의 정의 · 지점 · 섬 · 강화 목록은 양쪽 카탈로그가 같다고 봅니다.
         * @return 칸 수나 강화 수가 이 판과 맞지 않으면 아무것도 바꾸지 않고 false 입니다.
         */
        [[nodiscard]] bool applySnapshot( const SeaVoyageSnapshot& snapshot );
        /**
         * @brief 상태 칸을 읽은 뒤 부릅니다. 읽은 값이 이 판의 카탈로그와 맞으면(지점 수 · 산 강화 수 · 포탄의 표적과 칸) 강화 값을 다시 계산하고 true 입니다.
         * @return 맞지 않으면 false 입니다 — 그대로 돌리면 목록 밖을 읽으므로 읽기를 거절한다.
         */
        [[nodiscard]] bool acceptReadState();
        /** @brief 규칙을 돌리지 않는 쪽(클라이언트)이 항적만 흘립니다. */
        void stepWake( float32 deltaTime );
        /** @brief 그 자리의 수심(m)입니다. 섬 안은 0 입니다. */
        float32 computeDepth( const float2& position ) const;
        /** @brief 배 @p ship 이 흘수보다 얕은 곳에 얹혔습니다. */
        bool isAground( int32 ship ) const;
        /** @brief 닻을 내렸고 닻줄이 바닥에 닿습니다. */
        bool doesAnchorHold() const { return _bAnchorDown == SW_TRUE && computeDepth( _arrShip[kPlayerShip]._pose._position ) <= kRodeDepth; }
        /** @brief 물리 배에서 읽은 자세를 넣습니다. */
        void setPose( int32 ship, const SeaPose& pose ) { _arrShip[ship]._pose = pose; }
        void setAnchorDown( bool bDown ) { _bAnchorDown = bDown ? SW_TRUE : SW_FALSE; }
        /** @brief 플레이어 배의 모든 칸을 @p water(0..1)만큼 채웁니다(시나리오 · 확인용). */
        void setPlayerFlood( float32 water );
        /** @brief 규칙을 한 걸음 진행합니다. */
        void step( const SeaVoyageCommand& orders, float32 deltaTime );

        const SeaShip&              getShip( int32 ship ) const { return _arrShip[ship]; }
        const vector<SeaBall>&      getBalls() const { return _listBall; }
        const SeaFighter&           getPlayer() const { return _player; }
        int32                       getPlayerDeck() const { return isBoarding() && isRaided() == false ? kEnemyShip : kPlayerShip; } ///< 플레이어가 선 갑판의 배
        const vector<SeaFighter>&   getBoarders() const { return _listBoarder; }                                                     ///< 건너간 쪽(도착한 갑판의 로컬)
        bool                        isBoarding() const { return _bBoarding == SW_TRUE; }
        bool                        isRaided() const { return _bRaided == SW_TRUE; } ///< 적이 내 배로 넘어왔다
        bool                        isClosingIn() const;                             ///< 적이 현측전을 그만두고 붙으러 온다
        bool                        isBiting() const { return _bBiting == SW_TRUE; }
        int32                       getFishCount() const { return _fishCount; }
        const vector<SeaIslandDef>& getIslands() const { return _listIsland; }
        bool                        isCaptured() const { return _bCaptured == SW_TRUE; }
        bool                        isDiving() const { return _bDiving == SW_TRUE; }
        float32                     getBreath() const { return _breath; }
        float32                     getDiveDepth() const { return _diveDepth; }
        int32                       getGold() const { return static_cast<int32>( _wallet.getBalance( _currency ) ); }
        int32                       getUpgradeCount() const { return _upgradeCount; } ///< 산 강화 수(목록 순서대로 산다)
        /** @brief 다음에 살 강화입니다. 다 샀으면 nullptr 입니다. */
        const SeaUpgradeDef* findNextUpgrade() const;
        /** @brief 플레이어 배가 항구(보물 없는 지점) 반경 안입니다. */
        bool                      isInPort() const;
        int32                     getHitCount() const { return _hitCount; }
        int32                     getDockCount() const { return _dockCount; }
        bool                      isCharted( size_t site ) const { return site < _listCharted.size() && _listCharted[site] != 0; }
        int32                     getChartedCount() const;
        const vector<SeaSiteDef>& getSites() const { return _listSite; }
        /** @brief 플레이어 배에서 반경의 @p radiusScale 곱 안인 가장 가까운 지점입니다. 없으면 -1 입니다. */
        int32 findSiteAround( float32 radiusScale ) const;

        /** @brief @p shooter 의 어느 현측(0 우현, 1 좌현)이 @p target 을 겨눕니다. 사거리 밖이거나 각이 안 맞으면 -1 입니다. */
        static int32 findBearingSide( const SeaPose& shooter, const SeaPose& target, float32 range );
        /** @brief 조타 AI — 멀면 다가가고 사거리 안이면 현측을 돌립니다. @p outRudder 는 -1..1(+ 오른쪽)입니다. */
        static void computeHelm( const SeaPose& self, const SeaPose& target, float32 range, float32& outRudder, float32& outThrottle );
        /** @brief 배 로컬 갑판 좌표를 월드(x · z)로 옮깁니다. */
        static float2 toWorld( const SeaPose& pose, const float2& deck );
        static float2 toDeck( const SeaPose& pose, const float2& world );
        static float2 computeRight( const float2& forward ) { return float2{ forward._y, -forward._x }; }
        /** @brief 선원 @p crew 명에게 일을 나눕니다 — 구멍 막기, 물 푸기, 나머지는 포(승선 중이면 모두 싸운다). */
        static SeaCrewTasks assignCrew( const SeaShip& ship, int32 crew, bool bBoarding );

    private:
        /**
         * @brief 얹힌 AI 배의 키 · 추력을 여울에서 나오는 쪽으로 바꿉니다. 뱃머리가 섬을 보면 후진하고, 깊은 쪽을 보면 전진합니다.
         * @param previousThrottle 지난 걸음의 추력. 음수면 후진하던 중이라, 흘수를 막 넘은 자리에서 다시 섬으로 전진하지 않게 여유 수심까지 이어 뺀다.
         */
        void steerOffShoal( SeaShip& ship, float32 previousThrottle ) const;
        void stepShip( SeaShip& ship, float32 deltaTime );
        void stepWake( SeaShip& ship, float32 deltaTime );
        void fire( int32 shooter, int32 side );
        void stepBalls( float32 deltaTime );
        void stepBoarding( const SeaVoyageCommand& orders, float32 deltaTime );
        void stepSites( const SeaVoyageCommand& orders, float32 deltaTime );
        void walkPlayer( const float2& move, const SeaShipDef& deck, float32 deltaTime );
        void stepFishing( const SeaVoyageCommand& orders, float32 deltaTime );
        void buyNextUpgrade();
        /** @brief 목록 순서로 산 `_upgradeCount` 개의 강화 값(화력 · 누수 · 선원)을 내 배에 다시 계산합니다. */
        void applyUpgrades();

    private:
        PROPERTY( RuntimeState )
        SeaShip _arrShip[2]{};
        PROPERTY( RuntimeState )
        vector<SeaBall> _listBall{};
        PROPERTY( RuntimeState )
        vector<SeaFighter> _listBoarder{};
        PROPERTY( Transient )
        vector<SeaSiteDef> _listSite{}; ///< 카탈로그의 것(`initialize`). 아래 섬 · 강화 목록도 같다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        vector<uint8> _listCharted{}; ///< 지점 순서(0 · 1). 수는 `acceptReadState` 가 본다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        vector<uint8> _listLooted{};
        PROPERTY( Transient )
        vector<SeaIslandDef> _listIsland{};
        PROPERTY( RuntimeState )
        SeaFighter _player{};
        PROPERTY( RuntimeState )
        Countdown _strikeCooldown{};
        PROPERTY( RuntimeState )
        Countdown _fishTimer{}; ///< 입질까지, 입질 중이면 챌 수 있는 남은 시간
        PROPERTY( RuntimeState, Min = 0 )
        int32 _fishCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _engageTime{ 0.0f }; ///< 판이 열린 뒤 지난 시간(초)
        PROPERTY( RuntimeState )
        uint8 _bRaided{ SW_FALSE };
        PROPERTY( RuntimeState )
        uint8 _bFishing{ SW_FALSE };
        PROPERTY( RuntimeState )
        uint8 _bBiting{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        float32 _breath{ 1.0f };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _diveDepth{ 0.0f };
        PROPERTY( RuntimeState )
        Wallet _wallet{};
        PROPERTY( Transient )
        hashed_string _currency{}; ///< 카탈로그의 통화(`initialize`)
        PROPERTY( Transient )
        vector<SeaUpgradeDef> _listUpgrade{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _upgradeCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _hitCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _dockCount{ 0 };
        PROPERTY( RuntimeState )
        uint8 _bBoarding{ SW_FALSE };
        PROPERTY( RuntimeState )
        uint8 _bCaptured{ SW_FALSE };
        PROPERTY( RuntimeState )
        uint8 _bDiving{ SW_FALSE };
        PROPERTY( RuntimeState )
        uint8 _bAnchorDown{ SW_FALSE };
    };
} // namespace sw
