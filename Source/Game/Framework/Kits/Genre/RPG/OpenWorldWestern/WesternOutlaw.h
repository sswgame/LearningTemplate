/**
 * @file WesternOutlaw.h
 * @brief 플레이어 한 명의 서부극 삶입니다. 명예(`WesternHonor`), 법(`LawState`), 생존(`WesternSurvival`), 사냥한 사체와 가죽을 한 지역에 묶어 시계로 흘리고, 행동(`WesternInteraction`) 하나를 규칙들에 나눠 줍니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCarcass.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternSurvival.h"
#include "Game/Framework/Runtime/Gameplay/Law/CustodyState.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawState.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PeriodicProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct WesternHonorTierDef;

    class GameFlags;
    class ReputationState;
    class WesternCatalog;

    /**
     * @class WesternHonor
     * @brief 플레이어 한 명의 명예입니다. 평판은 빌려 씁니다(생성자의 @p reputation). 그 평판의 카탈로그에 `WesternCatalog::getHonorReputation()` 의 세력이 있어야 단계가 정해집니다.
     *        단계가 바뀌면 빌려 온 평판에 `ReputationEvent` 가 쌓입니다. 이벤트는 디렉터(`WesternGameModeComponent`)가 꺼내 알립니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API WesternHonor
    {
    public:
        REFLECT_BODY( DevReflect );
        WesternHonor( const WesternCatalog& catalog, ReputationState& reputation );

        /** @brief 이름이 붙은 행동(낯선 이 돕기, 낙인, 강도)을 반영하고, 실제로 바뀐 값을 반환합니다. 모르는 행동이면 0 을 반환합니다. */
        int32 applyAction( const hashed_string& actionID );
        /** @brief 범죄의 명예 변화를 반영합니다(목격 여부와 상관없이 적용합니다. 양심의 문제이기 때문입니다). */
        int32 applyCrime( const hashed_string& crimeID );

        int32         getValue() const;
        hashed_string getTierName() const;
        /** @brief 상점 값에 곱할 배율을 반환합니다(1 − 할인). */
        float32 computePriceScale() const;
        /**
         * @brief 단계마다의 대사 플래그를 @p inoutFlags 에 둡니다. 지금 단계의 플래그는 1로 켜고 다른 단계의 플래그는 지웁니다(대화 조건식이 읽습니다).
         */
        void applyDialogueFlags( GameFlags& inoutFlags ) const;

    private:
        /** @brief 지금 단계의 효과를 반환합니다. 단계가 없으면 nullptr 을 반환합니다. */
        const WesternHonorTierDef* findTier() const;
        FUNCTION( TestCallable )
        int32 changeValue( int32 delta );

    private:
        ReputationState*      _pReputation; ///< 빌려 온 평판
        const WesternCatalog* _pCatalog;
    };

    class Archive;
    class GameFlags;
    class Inventory;
    class ItemCatalog;
    class LootCatalog;
    class ReputationState;
    class Wallet;
    class WeatherState;
    class WesternStore;
    class WorldClock;

    // 플레이어가 세상에 하는 일의 목록이다. 칸은 이름, 씬 컴포넌트가 행동의 `_id` 로 싣는 값, 갇힌 동안에도 되는지다.
    // 열거자(`WesternInteractionType`) · 갇힘 표(`WesternOutlaw::performInteraction`) · id 고르기(`WesternInteractionComponent::findTypeID`)가 여기서 나온다 —
    // 종류를 더하면 여기 한 줄이고, 그 종류가 하는 일은 `WesternOutlaw::performInteraction` 의 갈래에 적는다.
    // id 식은 `WesternInteractionComponent.cpp` 에서만 펼치므로 그 컴포넌트의 칸 이름을 쓴다.
    // clang-format off
#define SW_WESTERN_INTERACTION_TYPE_LIST( X )                                                                                                                                  \
    X( Crime,          _crime.key(),       false ) /* 범죄를 저지른다(`_id` 는 `<Crime>`). 근처 사람이 보면 신고된다 */                                                           \
    X( HonorAction,    _honorAction.key(), false ) /* 이름 붙은 행동(`_id` 는 `<Honor><Action>`) */                                                                             \
    X( Hunt,           _animal.key(),      false ) /* 사냥감을 잡는다(`_id` 는 `<Animal>`, 무기 · 부위 · 맞힌 수) */                                                              \
    X( Skin,           hashed_string{},    false ) /* 가진 사체의 가죽을 모두 벗긴다 */                                                                                          \
    X( SellPelts,      hashed_string{},    false ) /* 가죽을 모두 판다 */                                                                                                        \
    X( PayBounty,      hashed_string{},    false ) /* 이 지역 현상금을 낸다 */                                                                                                   \
    X( Eat,            _food.key(),        true )  /* 먹는다(`_id` 는 `<Food>`) */                                                                                               \
    X( ChangeClothes,  _clothing.key(),    false ) /* 갈아입는다(`_id` 는 `<Clothing>`). 변장이라 수배가 빨리 식는다 */                                                            \
    X( SellCarcasses,  hashed_string{},    false ) /* 가진 사체를 통째로 정육점에 판다(썩은 사체는 값이 없다). 가죽을 벗긴 사체는 가죽 가방으로 옮겨져 여기서는 벗기지 않은 사체만 판다 */ \
    X( SilenceWitness, _honorAction.key(), false ) /* 이 자리의 목격자를 위협해 입을 막는다(`_id` 는 그 값을 치르는 `<Honor><Action>`). 아직 신고 전인 그 목격자의 신고가 지워진다 */     \
    X( Surrender,      hashed_string{},    false ) /* 이 지역 법에 항복한다(현상금이 형기로 바뀌고 갇힌다). 갇힌 동안에는 셋째 칸이 true 인 행동만 된다 */                             \
    X( ServeSentence,  hashed_string{},    true )  /* 남은 형기를 채운다(시계를 그만큼 건너뛴다) */                                                                              \
    X( PayBail,        hashed_string{},    true )  /* 보석금을 내고 나온다 */                                                                                                    \
    X( Escape,         hashed_string{},    true )  /* 탈옥한다(지역의 `escapeCrime` 이 신고된다) */                                                                              \
    X( PickGoods,      _goods.key(),       false ) /* 진열대에서 하나를 집는다(`_id` 는 가게가 파는 `<Item>`). 여기부터의 가게 행동은 `WesternStore` 가 한다 */                      \
    X( ReturnGoods,    hashed_string{},    false ) /* 집은 것을 모두 제자리에 둔다 */                                                                                            \
    X( Checkout,       hashed_string{},    false ) /* 계산대에서 바구니를 치른다 */                                                                                              \
    X( Cargo,          hashed_string{},    false ) /* 든 짐을 말에 싣거나, 든 것이 없으면 내린다 */                                                                               \
    X( CleanWeapon,    hashed_string{},    false ) /* 총포상에서 더러워진 총을 모두 닦는다(`<WeaponCare cleanCost>`) */                                                           \
    X( BuyProperty,    _business.key(),    false ) /* 부동산 · 사업을 산다(`_id` 는 `<Business>`) */
    // clang-format on

#define SW_WESTERN_INTERACTION_TYPE_ENUMERATOR( id, componentID, bAllowedInCell ) id,
    /** @brief 플레이어가 세상에 하는 일 하나의 종류입니다(씬의 `WesternInteractionComponent` 가 데이터로 고른다). 종류마다의 뜻은 목록 `SW_WESTERN_INTERACTION_TYPE_LIST` 에 있다. */
    ENUM()
    enum class WesternInteractionType : uint8
    {
        SW_WESTERN_INTERACTION_TYPE_LIST( SW_WESTERN_INTERACTION_TYPE_ENUMERATOR )
    };
#undef SW_WESTERN_INTERACTION_TYPE_ENUMERATOR

    /** @brief 행동 하나입니다. */
    struct WesternInteraction
    {
        hashed_string          _id{};
        hashed_string          _weapon{};
        hashed_string          _zone{};
        float3                 _position{};    ///< 일어난 자리(범죄 목격 판정)
        uint64                 _targetID{ 0 }; ///< 행동이 겨누는 목격자의 오브젝트 id(`SilenceWitness`)
        int32                  _hitCount{ 1 };
        WesternInteractionType _type{ WesternInteractionType::HonorAction };
        uint8                  _bAlarm{ SW_FALSE }; ///< 경보가 울리는 범죄(목격자가 없어도 곧바로 신고된다)
    };

    /**
     * @class WesternOutlaw
     * @brief 게임 디렉터가 하나 가지는 보통 클래스입니다(세이브는 디렉터가 `writeState` 로 싣는다). 지갑 · 평판 · 시계 · 플래그 · 날씨는 빌려 씁니다(필수 — 참조). 전리품 표 · 가방은 동물 정의가 켠다(`loot` 를 적은 동물이 있으면 있어야 한다).
     * @details 시간은 빌린 시계로 잰다 — `update` 가 지난번 뒤로 흐른 게임 시간과 넘은 날을 구해 생존 · 사체 · 현상금에 넘긴다. 잠과 빨리 감기(`AdvanceGameTime`)도 같은 길로 닿고, 형기도 시계를 넘겨 같은 길로 흐른다(그 몫만 코어에서 뺀다).
     *          돈의 단위는 카탈로그의 통화 하나다. 가죽 값(`WesternCarcass`)은 센트이므로 팔 때 달러로 내리고 남은 센트는 다음 판매로 넘긴다. 명예 단계의 할인 비율은 파는 값에 웃돈으로 얹는다.
     *          레드 데드 리뎀션 2 의 명예 · 현상금 · 코어 흐름을 따랐다(기억에 의존한 비교).
     */
    REFLECT( Abstract )
    class SW_KIT_API WesternOutlaw
    {
    public:
        REFLECT_BODY();

        static constexpr StateFormatDesc kStateFormat{ "WOTL" };

        /**
         * @brief 지역 @p regionID 에서 시작합니다. @p regionBaseTemperature 는 날씨 값을 더하기 전의 기온(섭씨)이고 @p sight 는 목격자의 시야입니다.
         * @param items 음식 · 옷 · 사냥 무기 조각을 찾는 공통 아이템 카탈로그입니다(빌린다).
         * @param pLoot 손질한 사체의 전리품 테이블(동물의 `loot`)을 굴릴 카탈로그입니다. 굴린 것은 빌린 가방(@p pInventory)에 든다.
         *              전리품 테이블을 적은 동물이 없는 카탈로그면 둘 다 nullptr 이어도 된다 — 적은 동물이 있는데 없으면 시작하지 않는다.
         * @return 전리품을 적은 동물이 있는데 전리품 카탈로그 · 가방이 없거나, 지역이 카탈로그에 없거나, 생존 수치를 열지 못하면 오류를 남기고 nullopt 입니다(시작하지 않는다).
         */
        [[nodiscard]] static optional<WesternOutlaw> make( const WesternCatalog& catalog, const ItemCatalog& items, const LootCatalog* pLoot, Wallet& wallet, ReputationState& reputation,
                                                           WorldClock& clock, GameFlags& flags, WeatherState& weather, Inventory* pInventory, const hashed_string& regionID,
                                                           float32 regionBaseTemperature, const AIPerceptionSettings& sight );
        /** @brief 빌린 카탈로그만 @p catalog · @p items 로 바꿉니다(지갑 · 평판 · 시계는 그대로). 법 · 생존 · 동물은 이어 읽는 `readState` 가 새 판으로 다시 연다 — 읽기 앞에서만 부른다. */
        void relinkCatalog( const WesternCatalog& catalog, const ItemCatalog& items );
        /**
         * @brief 월드의 @p frameTime 초와 빌린 시계가 지난번 뒤로 흐른 만큼 흘립니다. 대사 플래그를 맞춥니다.
         * @param bMounted 기수가 말을 탔으면 쏘는 추적의 총알을 기수 대신 말이 맞습니다(`getFrameMountDamage` — 말에 적용하는 것은 디렉터).
         * @details 프레임 시간은 씬의 세계 시계(`SceneTimeClocks`) 배속이 이미 곱해진 값이다. 데드아이의 느려짐도 그 배율로 닿으므로 시계 배율을 따로 바꾸지 않는다.
         */
        void update( GameSeconds frameTime, bool bMounted = false );
        /**
         * @brief 행동을 규칙에 넘깁니다. @p listCandidate 는 범죄를 볼 수 있는 후보입니다. 받아들였으면 true 입니다(모르는 id · 벗길 사체 없음 · 낼 현상금 없음 · 돈 모자람은 false).
         * @details 가게 행동은 @p pStore 가 하며 없으면 거절한다. 갇힌 동안의 제한은 가게 행동까지 여기 한 곳에서 건다.
         */
        [[nodiscard]] bool performInteraction( const WesternInteraction& deed, const vector<LawWitness>& listCandidate, WesternStore* pStore = nullptr );
        /** @brief 법이 지금 플레이어를 보는지 알립니다(보는 동안 수배가 식지 않는다). 후보 가운데 보안관이 플레이어 자리 @p position 을 보면 그렇습니다. */
        void updateSeenByLaw( const float3& position, const vector<LawWitness>& listCandidate );
        /** @brief 지난번에 부른 뒤 법이 플레이어(의 범죄)를 확인한 자리를 꺼냅니다 — 누가 본 범죄 · 경보가 울린 범죄 · 탈옥의 자리와 보안관이 본 자리. 없으면 비어 있습니다. */
        optional<float3> takeSighting()
        {
            const optional<float3> sighting = _sighting;
            _sighting.reset();
            return sighting;
        }
        /** @brief 법이 이미 아는 범죄(판을 열 때의 수배)를 신고된 것으로 적습니다. 명예와 목격 자리는 바꾸지 않습니다. 모르는 범죄이거나 이 지역에서 죄가 아니면 false 입니다. */
        [[nodiscard]] bool reportKnownCrime( const hashed_string& crimeID ) { return _law.reportCrime( crimeID, _regionID ) != 0; }
        /** @brief 사체를 들어 옮기는 규칙(`<Haul>`)에서 방금 한 사냥이 땅에 남긴 사체를 꺼냅니다(행동 자리가 사체 몸에 넘긴다). 규칙이 꺼졌으면 늘 비어 있습니다. */
        optional<WesternCarcass> takeDroppedCarcass()
        {
            const optional<WesternCarcass> dropped = _droppedCarcass;
            _droppedCarcass.reset();
            return dropped;
        }
        /** @brief 든 사체를 말에 실어 가진 것으로 만듭니다. 규칙(`<Haul>`)이 꺼졌거나, 모르는 동물이거나, 말이 가득 찼으면 false 입니다. */
        [[nodiscard]] bool loadCarcass( const WesternCarcass& carcass );

        int32         getHonorValue() const { return _honor.getValue(); }
        hashed_string getHonorTierName() const { return _honor.getTierName(); }
        int32         getBounty() const { return _law.getBounty( _regionID ); }
        int32         getWantedLevel() const { return _law.getWantedLevel( _regionID ); }
        int32         countPendingReports() const { return _law.countPendingReports(); }
        int64         getMoney() const;
        /** @brief 남은 형기(일)입니다. 갇히지 않았으면 0 입니다. */
        int32 getSentenceDays() const { return _custody.getRemainingDays( kPlayerPrisoner ); }
        int32 getDay() const;
        /** @brief 가진 사체 수입니다(사체를 들어 옮기는 규칙이면 말에 실은 것만 센다). */
        int32 getCarcassCount() const { return static_cast<int32>( _listCarcass.size() ); }
        int32 getPeltCount() const { return static_cast<int32>( _listPelt.size() ); }
        /** @brief 총마다의 때 가운데 가장 큰 값(0..100)입니다. */
        int32 getWorstFouling() const;
        /** @brief @p weaponID 의 때(0..100)입니다. */
        int32 getFouling( const hashed_string& weaponID ) const { return NamedCount::get( _listFouling, weaponID ); }
        int32 getPropertyCount() const { return static_cast<int32>( _listProperty.size() ); }
        /** @brief 지금 주인공입니다. 주인공을 나누지 않는 맵은 비어 있습니다. */
        const hashed_string& getProtagonist() const { return _protagonist; }
        /** @brief 판을 열 때의 주인공을 적습니다(조건 없이). */
        void setStartingProtagonist( const hashed_string& id ) { _protagonist = id; }
        /** @brief 주인공을 바꿉니다(GTA V 의 전환). 같은 사람 · 빈 이름 · 수배 중 · 갇힘 · 데드아이 중이면 false 입니다. 지갑 · 명예 · 사업은 함께 씁니다. */
        [[nodiscard]] bool     switchProtagonist( const hashed_string& id );
        const WesternSurvival& getSurvival() const { return _survival; }
        /** @brief 지난 `update` 에서 시계가 흐른 게임 시간(시)입니다. 디렉터가 말들에 넘겨 말도 같은 시계로 먹고 솔질이 식는다. */
        float32 getFrameGameHours() const { return _frameGameHours; }
        /** @brief 지난 `update` 에서 넘어간 날 수입니다(가게 재입고가 읽는다). */
        int32 getFrameDayCount() const { return _frameDayCount; }
        /** @brief 지난 `update`(`bMounted` 로 불렀을 때)에서 탄 말이 맞아야 할 총상입니다. 디렉터가 말에 적용합니다. */
        float32 getFrameMountDamage() const { return _frameMountDamage; }
        /** @brief 데드아이 켜기 · 끄기 · 표시처럼 생존 상태를 바꾸는 쪽(디렉터)이 씁니다. */
        WesternSurvival& getMutableSurvival() { return _survival; }
        /** @brief 법 쪽에서 생긴 일을 꺼냅니다(로그는 `update` 가 남겼다). 디렉터가 소리로 알린다. */
        void pollLawEvents( vector<LawEvent>& outListEvent ) { _lawEventBuffer.takeAll( outListEvent ); }

        /**
         * @brief 법 · 구금 · 생존 · 사체 · 가죽 · 넘긴 센트 · 전리품 난수 · 지난 `update` 의 시계와 코어에서 뺄 형기 시간을 씁니다. 지갑 · 평판 · 시계는 판 상태가 싣는다.
         *        `writeState` 의 바이트로 바꿉니다. 깨졌거나 모르는 동물이면 그대로 두고 false 입니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        WesternOutlaw( const WesternCatalog& catalog, const ItemCatalog& items, const LootCatalog* pLoot, Wallet& wallet, ReputationState& reputation, WorldClock& clock, GameFlags& flags,
                       WeatherState& weather, Inventory* pInventory, const hashed_string& regionID, float32 regionBaseTemperature, const AIPerceptionSettings& sight,
                       WesternSurvival&& survival );

        [[nodiscard]] bool commitCrime( const WesternInteraction& deed, const vector<LawWitness>& listCandidate );
        [[nodiscard]] bool hunt( const WesternInteraction& deed );
        [[nodiscard]] bool skinCarcasses();
        [[nodiscard]] bool sellPelts();
        [[nodiscard]] bool sellCarcasses();
        [[nodiscard]] bool surrender();
        [[nodiscard]] bool serveSentence();
        [[nodiscard]] bool cleanWeapons();
        [[nodiscard]] bool buyProperty( const hashed_string& id );
        /** @brief 산 사업마다 주기가 찬 횟수만큼 수입을 지갑에 넣습니다(여러 날을 한 번에 건너뛰어도 주기마다 한 번). */
        void payIncome();
        /**@brief 센트로 센 값에 명예 웃돈을 얹어 달러로 지갑에 넣고 남은 센트는 다음 판매로 넘깁니다(가죽 · 사체 판매가 함께 쓴다). */
        void payCents( int32 cents );
        /** @brief 법 쪽에서 생긴 일을 한 줄 로그로 남기고 `pollLawEvents` 가 꺼낼 곳에 둡니다. */
        void    logLawEvents();
        float32 computeAirTemperature() const;

    private:
        /** @brief 구금 기록에서 플레이어의 열쇠입니다. 씬 오브젝트 id 가 아니라 `remapObjectIDs` 를 부르지 않습니다. */
        static constexpr uint64 kPlayerPrisoner = 1;

        PROPERTY( NoSave )
        WesternHonor _honor;
        PROPERTY( RuntimeState )
        LawState _law; ///< 읽기 전에 카탈로그로 새로 만든다. 카탈로그 검사는 그 형식의 `validateRead` 다
        PROPERTY( RuntimeState )
        CustodyState _custody; ///< 법과 같다. 갇힘은 규칙뿐이고 감옥 벽은 없다(shortcut: 감옥 맵이 생기면 `HoldingCellComponent` 로 가둔다)
        PROPERTY( NoSave )
        NotificationBuffer<LawEvent> _lawEventBuffer; ///< `pollLawEvents`
        PROPERTY( RuntimeState )
        WesternSurvival _survival; ///< 법과 같다
        PROPERTY( NoSave )
        LawPerceptionSight _sight;
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{}; ///< 전리품 난수
        PROPERTY( RuntimeState )
        vector<WesternCarcass> _listCarcass{};
        PROPERTY( RuntimeState )
        vector<WesternPelt> _listPelt{};
        PROPERTY( RuntimeState )
        vector<NamedCount> _listFouling{}; ///< 총(아이템 id)마다의 때 0..100
        PROPERTY( RuntimeState )
        vector<NamedCount> _listProperty{}; ///< 산 사업(id)마다 마지막으로 수입이 찬 게임 날
        PROPERTY( RuntimeState )
        hashed_string    _protagonist{};
        Wallet*          _pWallet;     ///< 빌린 지갑(늘 있다)
        ReputationState* _pReputation; ///< 빌린 평판(늘 있다)
        WorldClock*      _pClock;      ///< 빌린 시계(늘 있다)
        GameFlags*       _pFlags;      ///< 빌린 플래그(늘 있다)
        WeatherState*    _pWeather;    ///< 빌린 날씨(늘 있다)
        Inventory*       _pInventory;  ///< 빌린 가방(전리품을 적은 동물이 없으면 nullptr 일 수 있다)
        PROPERTY( NoSave )
        hashed_string         _regionID;
        const WesternCatalog* _pCatalog;
        const ItemCatalog*    _pItemCatalog; ///< 빌린 아이템 카탈로그(음식 · 옷 · 사냥 무기 조각)
        const LootCatalog*    _pLoot;        ///< 빌린 전리품 카탈로그(전리품을 적은 동물이 없으면 nullptr 일 수 있다)
        PROPERTY( RuntimeState, Min = 0 )
        float64 _lastClockHours{ 0.0 }; ///< 지난 `update` 의 시계(날 × 24 + 시)
        PROPERTY( RuntimeState, Min = 0 )
        float32 _fedHours{ 0.0f }; ///< 다음 `update` 의 흐른 시간 가운데 코어를 깎지 않는 몫(형기 — 감옥은 먹여 준다)
        PROPERTY( NoSave )
        float32 _regionBaseTemperature;
        PROPERTY( NoSave )
        float32 _frameGameHours{ 0.0f }; ///< 지난 `update` 에서 흐른 게임 시간(시)
        PROPERTY( NoSave )
        int32 _frameDayCount{ 0 }; ///< 지난 `update` 에서 넘어간 날 수
        PROPERTY( NoSave )
        optional<float3> _sighting{}; ///< 법이 방금 확인한 로컬 자리. 디렉터가 같은 일감 안에서 가져가 절대 자리로 싣는다(`WesternGameModeComponent::recordSighting`)
        PROPERTY( NoSave )
        optional<WesternCarcass> _droppedCarcass{}; ///< 방금 한 사냥이 땅에 남긴 사체. 행동 자리가 같은 일감 안에서 가져간다(`takeDroppedCarcass`)
        PROPERTY( NoSave )
        float32 _frameMountDamage{ 0.0f }; ///< 지난 `update` 에서 탄 말이 맞을 총상
        PROPERTY( RuntimeState )
        int32 _centsCarry{ 0 }; ///< 팔고 남은 센트(1 달러 아래)
        PROPERTY( RuntimeState )
        uint8 _bClockSeen : 1; ///< `_lastClockHours` 를 잡았다
    };
} // namespace sw
