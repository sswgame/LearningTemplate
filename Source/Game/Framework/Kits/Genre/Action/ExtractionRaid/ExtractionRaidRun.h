/**
 * @file ExtractionRaidRun.h
 * @brief 출격 한 번의 규칙입니다(엔진 시계 · 렌더를 모른다). 수평면(x, z) 위에서 기지 → 출격 → 탈출 · 쓰러짐 · 시간 초과를 결정적으로 돌립니다.
 * @details 기지(안전 구역)에서는 보관함과 가방 사이로 옮기고, 기지를 나서면 출격이다. 출격 중에는 시야 원뿔 안의 봇만 겨눌 수 있고,
 *          탄의 관통 등급이 방어구 등급보다 낮으면 둔상만 넘어가며, 뚫은 탄은 출혈을 남긴다. 플레이어의 방어구 등급은 장비 칸에 낀 것의 등급이고 가방에 든 방어구는 막지 않는다.
 *          탈출구에서 버티면 가방과 낀 장비가 보관함으로 가고 쓰러지거나 시간이 다하면 둘 다 잃는다.
 *          시야 판정은 공용 `VisionConeComponent::isVisible`(원뿔 + 기척 반지름)에 벽 가림(`ExtractionRaidCatalog::isBlocked`)을 더한 것이고 플레이어와 봇이 함께 쓴다.
 *          쏠 수 있는 것은 보이는 것뿐이라 벽은 탄도 막는다. 벽 뒤로 숨으면 쫓던 봇이 놓치고(기지와 같다), 봇은 플레이어까지 곧은 길이 트였을 때만 움직여 벽을 지나지 않는다.
 *          기지의 커서는 보관함의 찬 칸 다음에 창구의 거래(가게 진열 · 제작법 · 의뢰)를 차례로 돈다. 거래 데이터(`ExtractionRaidCounter`)가 없으면 보관함만 돈다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidStash.h"
#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Duration;
    class ExtractionRaidCatalog;
    struct ExtractionRaidHit;
    struct ExtractionRaidRules;
    struct ExtractionRaidWeaponFragment;
    struct ItemDef;
    struct Radians;

    /** @brief 판의 단계입니다. 판의 승패는 디렉터의 `MatchResult` 다. */
    ENUM()
    enum class ExtractionRaidPhase : uint8
    {
        Base = 0, ///< 기지 안. 보관함이 열려 있다
        Raid,     ///< 출격 중. 보관함이 잠겨 있다
        Settled   ///< 정산이 끝났다
    };

    /** @brief 출격이 끝난 까닭입니다. */
    ENUM()
    enum class ExtractionRaidResult : uint8
    {
        Ongoing = 0,
        Extracted, ///< 탈출했다. 가방이 보관함으로 갔다
        Downed,    ///< 쓰러졌다. 가방을 잃었다
        Expired    ///< 시간이 다했다. 가방을 잃었다
    };

    /** @brief 창구의 거래 하나의 갈래입니다. */
    ENUM()
    enum class ExtractionRaidOfferType : uint8
    {
        Buy = 0, ///< 가게에서 하나 산다
        Craft,   ///< 보관함의 재료로 만든다
        Quest    ///< 의뢰를 받거나 납품한다
    };

    /** @brief 창구의 거래 하나입니다(`ExtractionRaidRun::make` 가 데이터에서 편다). */
    struct ExtractionRaidOffer
    {
        hashed_string           _id{}; ///< 아이템 · 제작법 · 의뢰 id
        ExtractionRaidOfferType _type{ ExtractionRaidOfferType::Buy };
    };

    /** @brief 이번 걸음의 명령입니다. 누름(`_b...`)은 한 걸음에만 씁니다. */
    struct ExtractionRaidCommand
    {
        float2 _move{ 0.0f, 0.0f };
        bool   _bFire{ false };
        bool   _bInteract{ false }; ///< 기지: 커서 칸을 가방으로 꺼내거나 커서의 거래를 한다. 출격: 곁의 상자 · 쓰러진 봇을 뒤진다
        bool   _bHeal{ false };
        bool   _bStore{ false };  ///< 기지: 가방의 마지막 칸을 보관함에 넣는다
        bool   _bCursor{ false }; ///< 기지: 커서를 다음 찬 보관함 칸이나 다음 거래로 옮긴다
        bool   _bEquip{ false };  ///< 기지 · 출격: 가방에 낀 것보다 등급이 높은 방어구 · 총이 있으면 끼고(끼던 것은 가방으로), 없으면 낀 것을 벗어 가방에 넣는다
        bool   _bSell{ false };   ///< 기지: 커서의 보관함 칸을 통째로 판다
    };

    /** @brief 몸 하나의 체력과 출혈입니다. 플레이어와 봇이 같은 것을 쓴다. */
    REFLECT()
    struct SW_KIT_API ExtractionRaidBody
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        HealthStateMachine _health{};
        PROPERTY( RuntimeState )
        Countdown _bleedTick{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _bleedCount{ 0 }; ///< 출혈 겹 수(0 이면 피를 흘리지 않는다)

        /** @brief 한 발 @p hit 을 받습니다. 막히지 않았고 @p bBleed 면 출혈이 한 겹 늡니다(`maxBleedCount` 까지). */
        void takeHit( const ExtractionRaidRules& rules, const ExtractionRaidHit& hit, bool bBleed );
        /** @brief 출혈을 흘립니다. `bleedInterval` 마다 겹 수 x `bleedDamage` 를 체력에서 바로 깎습니다. */
        void updateBleed( const ExtractionRaidRules& rules, GameSeconds frameTime );
        void stopBleed();
    };

    /** @brief 봇 하나의 상태입니다(정의는 카탈로그의 같은 번호). 쓰러진 봇은 전리품이 남은 주검이다. */
    REFLECT()
    struct ExtractionRaidBotState
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        ExtractionRaidBody _body{};
        PROPERTY( RuntimeState )
        float2 _position{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _facing{ 0.0f, -1.0f };
        PROPERTY( RuntimeState )
        Countdown _fire{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _lootLeft{ 0 };
        PROPERTY( RuntimeState )
        bool _bAlerted{ false }; ///< 플레이어를 보았거나 맞았다
    };

    /**
     * @class ExtractionRaidRun
     * @brief 기지에서 시작해 출격하고 정산까지 가는 한 판입니다. 카탈로그는 빌리므로 이 객체보다 오래 살아야 합니다.
     * @details `Abstract`: 카탈로그와 보관함을 받아야 서므로 리플렉션이 만들지 않는다. 기본 생성자가 없고 만들기가 실패할 수 있어 `make` 로만 만든다.
     */
    REFLECT( Abstract )
    class SW_KIT_API ExtractionRaidRun
    {
    public:
        REFLECT_BODY();

        /**
         * @brief 보관함 @p stash(진행 파일에서 읽은 것이거나 빈 것)로 새 판을 열고 기지에 세웁니다. 보급을 채운 뒤 시작합니다.
         * @p counter 는 거점 창구의 데이터이고(빌림) 비면 창구 없는 판입니다. 의뢰 카탈로그는 @p stash 를 만든 것과 같아야 합니다.
         * @return @p seed 가 0 이거나, 카탈로그의 아이템이 보관함의 아이템 카탈로그에 없거나, 봇의 탄 · 체력이 틀리거나, 창구 데이터가 이 판에서 못 하는 것이면 오류를 남기고 빈 값입니다.
         */
        [[nodiscard]] static optional<ExtractionRaidRun> make( const ExtractionRaidCatalog& catalog, ExtractionRaidStash&& stash, uint32 seed, const ExtractionRaidCounter& counter = {} );

        void update( GameSeconds frameTime, const ExtractionRaidCommand& command );
        /**
         * @brief 자동 플레이의 명령입니다. 기지에서는 가방에 들어가는 탄 · 방어구 · 총 · 치료를 꺼내고(창구는 쓰지 않는다), 가방에 더 나은 장비가 있으면 끼고, 가까운 탈출구로 걸으며 보이는 봇을 쏘고 곁의 상자 · 주검을 뒤지고 다치면 치료합니다.
         * @details 플레이어와 같은 명령만 낸다(자리를 옮기거나 규칙을 건너뛰지 않는다). 벽은 모서리를 돌아서 간다(`findWaypoint`).
         *          @p frameTime 은 이 명령을 쓸 걸음의 시간이다 — 갈 점이 한 걸음보다 가까우면 스틱을 덜 밀어 그 점에 선다(지나치면 모서리에서 다음 마디를 놓친다).
         */
        ExtractionRaidCommand makeBotCommand( GameSeconds frameTime ) const;

        // ---- 시나리오 · 테스트가 자리를 잡는 함수(판정은 평소 규칙 그대로) ----
        void placePlayer( const float2& position ) { _position = position; }
        /** @brief 바라보는 방향을 @p direction 으로 돌립니다. 길이가 없으면 그대로입니다. */
        void facePlayer( const float2& direction );
        void setPacified( bool bPacified ) { _bPacified = bPacified ? SW_TRUE : SW_FALSE; }
        /** @brief 플레이어가 @p damage 를 맞습니다(방어구 판정 없이). */
        void hurtPlayer( float32 damage );
        /** @brief 출격 중이면 남은 시간을 @p remaining 으로 바꿉니다. */
        void setRaidClock( Duration remaining );

        // ---- 읽기 ----
        ExtractionRaidPhase                   getPhase() const { return _phase; }
        ExtractionRaidResult                  getResult() const { return _result; }
        const ExtractionRaidSettlement&       getSettlement() const { return _settlement; }
        const ExtractionRaidStash&            getStash() const { return _stash; }
        const ExtractionRaidBody&             getPlayer() const { return _player; }
        const vector<ExtractionRaidBotState>& getBots() const { return _listBot; }
        /** @brief 상자 @p index 에 남은 개수입니다. */
        int32         getCrateLeft( size_t index ) const { return _listCrateLeft[index]; }
        const float2& getPosition() const { return _position; }
        const float2& getFacing() const { return _facing; }
        int32         getCursor() const { return _cursor; }
        int32         getShotCount() const { return _shotCount; }
        int32         getBlockedCount() const { return _blockedCount; }
        /** @brief 출격의 남은 시간(s)입니다. 기지에서는 0 입니다. */
        float32 getRaidTimeLeft() const { return _raidClock.getRemaining(); }
        /** @brief 탈출까지 더 버텨야 하는 시간(s)입니다. 탈출구 밖이면 0 입니다. */
        float32 getExtractTimeLeft() const { return _extractHold.getRemaining(); }
        /** @brief 플레이어의 시야(원뿔 또는 기척 반지름) 안에 봇 @p index 가 있고 사이에 벽이 없으면 true 입니다. 쓰러진 봇도 같은 판정입니다. */
        bool  isBotVisible( size_t index ) const;
        int32 countVisibleBots() const;
        int32 countLivingBots() const;
        /** @brief 장비 칸에 낀 방어구의 등급입니다. 낀 것이 없으면 0(맨몸)입니다. 가방에 든 방어구는 세지 않습니다. */
        int32 computeArmorTier() const;
        /** @brief 낀 총의 등급입니다. 낀 것이 없으면 0 입니다. */
        int32 computeWeaponTier() const;
        /** @brief 가방에서 낀 것보다 등급이 높은 방어구(없으면 총) 가운데 가장 높은 것의 칸입니다. 없으면 빈 값입니다. 장비 명령이 낄 것이고, 자동 플레이와 HUD 안내가 같은 판정을 봅니다. */
        optional<int32> findBetterGearSlot() const;
        /** @brief 가방의 탄(`ExtractionRaidAmmoFragment` 가 있는 아이템) 가운데 관통 등급이 가장 높은 것입니다. 없으면 nullptr 입니다. */
        const ItemDef* findLoadedAmmo() const;

        /** @brief 커서가 가리키는 거래입니다. 보관함 칸이면 nullptr 입니다. */
        const ExtractionRaidOffer* findSelectedOffer() const;
        /** @brief 창구의 가게입니다. 없으면 nullptr 입니다. */
        const ShopManager* findShops() const { return _shops.has_value() ? &*_shops : nullptr; }
        /** @brief 창구가 쓰는 가게 id(`<Rules shop>`)입니다. */
        const hashed_string&         getShopID() const;
        const ExtractionRaidCounter& getCounter() const { return _counter; }
        /** @brief 가게 통화의 잔액입니다. 가게가 없으면 0 입니다. */
        int64 computeMoney() const;
        /** @brief 끝낸 의뢰의 수입니다. */
        int32 countCompletedQuests() const;

        /** @brief 상태 칸과 계정 · 가방 · 낀 장비 · 가게를 씁니다. 읽은 뒤 봇 · 상자 · 커서 범위가 카탈로그와 다르면 거절합니다. */
        SW_DECLARE_STATE_IO();

    private:
        friend struct ExtractionRaidRunTestAccess; ///< 테스트만 비공개 멤버를 본다

        ExtractionRaidRun( const ExtractionRaidCatalog& catalog, ExtractionRaidStash&& stash );

        void updateBase( const ExtractionRaidCommand& command );
        void updateRaid( GameSeconds frameTime, const ExtractionRaidCommand& command );
        void updateBots( GameSeconds frameTime );
        void updateExtraction( GameSeconds frameTime );
        /** @brief 플레이어가 @p step 만큼 걷습니다. 벽에 막히면 막힌 축을 빼고 남은 축으로만 갑니다(벽을 따라 미끄러진다). */
        void walk( const float2& step );
        void moveCursor();
        void storeLastBagSlot();
        /** @brief 창구의 거래 @p offer 를 합니다. 할 수 없으면 그대로입니다. */
        void trade( const ExtractionRaidOffer& offer );
        void deploy();
        void settle( ExtractionRaidResult result );
        bool tryFire();
        bool tryLoot();
        bool tryHeal();
        /** @brief 장비 명령 하나입니다(`ExtractionRaidCommand::_bEquip`). 끼거나 벗었으면 true 입니다. */
        bool tryEquip();
        /** @brief 사거리 안에서 보이는 가장 가까운 산 봇입니다. */
        optional<size_t> findTarget() const;
        bool             isInExit() const;
        /** @brief 가방에서 `tryHeal` 이 쓸 치료 아이템(`ExtractionRaidHealFragment` 가 있는 것, 앞 칸부터)입니다. 없으면 nullptr 입니다. */
        const ItemDef* findCarriedHeal() const;
        /** @brief 아이템 정의입니다. 보관함이 쥔 카탈로그 한 벌이고, 탄 · 방어구 · 총 · 치료의 수치는 그 조각에 있다. */
        const ItemCatalog& getItems() const { return _stash.getBag().getCatalog(); }
        /** @brief 보관함 칸 @p stashSlot 이 자동 플레이가 꺼낼 것(탄 · 방어구 · 치료이고 가방에 통째로 들어간다)이면 true 입니다. */
        bool isWorthPacking( int32 stashSlot ) const;
        /**
         * @brief 지금 자리에서 @p goal 로 가려면 먼저 걸어갈 점입니다. 사이에 벽이 없으면 @p goal 그대로입니다.
         * @details 벽 모서리를 잇는 가시성 그래프에서, 곧게 닿는 마디 가운데 @p goal 까지 남은 길이가 가장 짧은 것이다. 벽이 몇 개뿐인 판이라 부를 때마다 새로 센다. 길이 없으면 @p goal 이다(그 판은 시간 초과로 끝난다).
         */
        float2 findWaypoint( const float2& goal ) const;
        /** @brief @p eye 에서 @p facing 으로 선 눈의 원뿔 · 기척 반지름 안에 @p target 이 있으면 true 입니다(공용 시야 판정을 수평면 자리로 부른다). 벽은 부르는 쪽이 본다. */
        static bool isInSight( const float2& eye, const float2& facing, const float2& target, float32 range, Radians halfAngle, float32 nearRadius );
        bool        isInBase() const;
        /** @brief 총 칸에 낀 총입니다. 낀 것이 없으면 nullptr(`<Rules>` 의 총)입니다. */
        const ExtractionRaidWeaponFragment* findWornWeapon() const;

    private:
        const ExtractionRaidCatalog* _pCatalog;
        PROPERTY( CustomSave )
        ExtractionRaidStash _stash;
        PROPERTY( CustomSave )
        optional<ShopManager> _shops{};
        PROPERTY( NoSave )
        ExtractionRaidCounter _counter{};
        PROPERTY( NoSave )
        vector<ExtractionRaidOffer> _listOffer{}; ///< 데이터에서 편 거래(진열 · 제작법 · 의뢰 차례). 상태가 아니다
        PROPERTY( RuntimeState )
        ExtractionRaidBody _player{};
        PROPERTY( RuntimeState )
        vector<ExtractionRaidBotState> _listBot{};
        PROPERTY( RuntimeState )
        vector<int32> _listCrateLeft{}; ///< 상자마다 남은 개수(카탈로그 순서)
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        ExtractionRaidSettlement _settlement{};
        PROPERTY( RuntimeState )
        float2 _position{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _facing{ 0.0f, 1.0f };
        PROPERTY( RuntimeState )
        Countdown _raidClock{};
        PROPERTY( RuntimeState )
        Countdown _fire{};
        PROPERTY( RuntimeState )
        Countdown _extractHold{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _cursor{ 0 }; ///< 기지에서 고른 것 — 보관함 칸 번호이고, 칸 수부터는 `_listOffer` 의 번호다
        PROPERTY( RuntimeState, Min = 0 )
        int32 _shotCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _blockedCount{ 0 }; ///< 봇의 방어구에 막힌 내 탄
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bPacified{ SW_FALSE };
        PROPERTY( RuntimeState )
        ExtractionRaidPhase _phase{ ExtractionRaidPhase::Base };
        PROPERTY( RuntimeState )
        ExtractionRaidResult _result{ ExtractionRaidResult::Ongoing };
    };
} // namespace sw
