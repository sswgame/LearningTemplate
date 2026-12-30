/**
 * @file MonsterInstance.h
 * @brief 몬스터 개체입니다. 개체값(IV 0~31), 노력치(EV, 능력치 하나당 252, 합 510), 성격, 3세대 이후 능력치 공식, 경험치와 레벨업, 기술 배우기(4슬롯과 PP),
 *        진화(레벨, 아이템, 친밀도), 파티 6마리와 박스 보관을 다룹니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/MonsterCollectorCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/BondRules.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    struct DeterministicRandom32;
    class ValidationContext;

    /** @brief 기술 슬롯 하나입니다. */
    REFLECT()
    struct MonsterMoveSlot
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _moveID{};
        PROPERTY( Min = 0 )
        int32 _pp{ 0 };
        PROPERTY( Min = 0 )
        int32 _ppMax{ 0 };

        bool isEmpty() const { return _moveID.empty(); }
    };

    /** @brief 개체 하나(잡은 몬스터, 야생, 트레이너의 몬스터)입니다. 능력치 `_arrStat` 는 `MonsterInstance::computeStats` 가 채웁니다. */
    REFLECT( ReadValidate = validateRead )
    struct SW_KIT_API MonsterInstance
    {
        REFLECT_BODY();
        /** @brief 성장에서 일어난 일입니다. */
        struct GrowthEvent
        {
            ENUM()
            enum class Type : uint8
            {
                LevelUp = 0,
                LearnedMove,
                MoveLearnBlocked, ///< 슬롯 네 개가 다 찼다. 게임이 "무엇을 잊을까"를 묻고 `learnMove( …, slot )` 을 호출한다
                CanEvolve,        ///< 레벨이나 친밀도 진화 조건이 맞았다(`_id` 는 진화할 종). 게임이 B 취소를 받고 `evolve` 를 호출한다
            };
            hashed_string _id{}; ///< 기술이나 종의 id
            int32         _level{ 0 };
            Type          _type{ Type::LevelUp };
        };

        static constexpr int32 kMoveSlotCount = 4;
        /** @brief `writeState` 가 쓰는 개체 하나의 최소 바이트 수입니다(리플렉션 머리 12 + 이름 3개 12 + 고정 배열 넷의 개수 16 + 기술 슬롯 48 + 개체값, 노력치, 능력치 72 + 경험치 8 + 정수 4개 16 + 상태 8. 친밀도는 관계 값(`BondValue`)이라 실제는 이보다 크다). */
        static constexpr uint32 kStateMinBytes = 192;

        PROPERTY( RuntimeState )
        hashed_string _speciesID{};
        PROPERTY( RuntimeState )
        hashed_string _natureID{};
        PROPERTY( RuntimeState )
        string _nickname{};
        PROPERTY( RuntimeState )
        hashed_string _heldItemID{}; ///< 지닌 물건(`<Trait item="true">`). 비면 없음
        PROPERTY( RuntimeState )
        MonsterMoveSlot _arrMove[kMoveSlotCount]{};
        PROPERTY( RuntimeState, Min = 0, Max = MonsterInstance::kMaxIv )
        int32 _arrIv[kMonsterStatCount]{ 0, 0, 0, 0, 0, 0 };
        PROPERTY( RuntimeState, Min = 0, Max = MonsterInstance::kMaxEvPerStat )
        int32 _arrEv[kMonsterStatCount]{ 0, 0, 0, 0, 0, 0 };
        PROPERTY( RuntimeState, Min = 1 )
        int32 _arrStat[kMonsterStatCount]{ 1, 1, 1, 1, 1, 1 }; ///< 지금 레벨의 능력치(HP 는 최대 HP)
        PROPERTY( RuntimeState, Min = 0 )
        int64 _exp{ 0 }; ///< 총 경험치
        PROPERTY( RuntimeState, Min = 1, Max = MonsterCollectorCatalog::kMaxLevel )
        int32 _level{ 1 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _hp{ 1 };
        PROPERTY( RuntimeState )
        BondValue _friendship{}; ///< 범위와 시작값은 카탈로그의 `getFriendshipRules`(범위는 `isKnownTo` 가 본다)
        PROPERTY( RuntimeState, Min = 0, Max = MonsterInstance::kMaxStatusTurns )
        int32 _statusTurns{ 0 }; ///< 수면의 남은 턴, 맹독의 n
        PROPERTY( RuntimeState )
        MonsterStatus _status{ MonsterStatus::None };
        PROPERTY( RuntimeState )
        EvolutionRecord _evolution{}; ///< 되돌리기 기록과 거절한 레벨
        PROPERTY( RuntimeState, Min = 0 )
        int32 _hatchStepsLeft{ 0 }; ///< 0 보다 크면 알이고 남은 걸음 수다. 알은 HP 0 이라 싸우지 못하고 쉼터도 되살리지 않는다

        int32 getMaxHP() const { return _arrStat[static_cast<size_t>( MonsterStat::HP )]; }
        int32 getStat( MonsterStat stat ) const { return _arrStat[static_cast<size_t>( stat )]; }
        bool  isFainted() const { return _hp <= 0; }
        bool  isEgg() const { return _hatchStepsLeft > 0; }
        /**
         * @brief 색이 다른 개체인지입니다(`MonsterBattleRules::_alternateColorOdds`).
         * @details 개체값과 성격의 해시로 정한다(포켓몬 2 세대의 개체값 판정). 상태 칸 · 난수를 더 쓰지 않고, 진화해도 그대로다.
         */
        bool  isAlternateColor( const MonsterCollectorCatalog& catalog ) const;
        int32 countMoves() const;
        /** @brief PP 가 남은 기술이 하나라도 있으면 true 입니다. 없으면 기술 명령이 발버둥이 됩니다(`MonsterBattleRules::makeStruggleMove`). */
        bool hasUsableMove() const;
        /** @brief 이 기술을 가진 슬롯을 반환합니다. 없으면 비어 있습니다. */
        optional<int32> findMoveSlot( const hashed_string& moveID ) const;
        /**
         * @brief 개체 하나(종, 성격, 별명, 기술 슬롯, 개체값, 노력치, 능력치, 경험치, 레벨, HP, 친밀도, 상태이상)를 씁니다. 보관함과 전투가 함께 씁니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 바이트가 깨졌거나 값이 범위 밖이면 상태를 바꾸지 않고 false 를 반환합니다(id 가 카탈로그에 있는지는 `isKnownTo` 입니다).
         */
        SW_DECLARE_STATE_IO() { io.reflected( *this ); }
        /** @brief 칸 사이 규칙(`isStateConsistent`)을 어기면 오류를 적어 읽기를 거절합니다(`REFLECT( ReadValidate )`). 이 개체를 안쪽 구조체 칸으로 싣는 보관함 · 전투에서도 원소마다 돈다. */
        void validateRead( ValidationContext& context ) const;
        /** @brief 종, 성격, 기술, 지닌 물건이 모두 카탈로그에 있고 친밀도가 카탈로그 범위 안인지입니다. 카탈로그를 가진 쪽이 읽은 뒤에 봅니다. */
        [[nodiscard]] bool isKnownTo( const MonsterCollectorCatalog& catalog ) const;

        // 개체에 대한 규칙입니다(상태 없음).
        // 능력치 공식(3세대 이후)은 다음과 같다.
        static constexpr int32 kMaxIv          = 31;
        static constexpr int32 kMaxEvPerStat   = 252;
        static constexpr int32 kMaxEvTotal     = 510;
        static constexpr int32 kMaxStatusTurns = 16; ///< `_statusTurns` 의 상한이다(맹독의 n 이 15 에서 멈추고 다음 값으로 16 을 둔다. 수면은 3 까지)

        /**
         * @brief 종과 레벨로 새 개체를 만듭니다. 개체값은 0..31 을 굴리고 성격은 카탈로그의 성격 중 하나를 굴립니다(시드가 같으면 같은 개체가 나옵니다).
         * @details 기술은 그 레벨까지 배우는 것 중 마지막 네 개다. 종이 없거나 레벨이 1 ~ `kMaxLevel` 밖이면 빈 종 id 의 개체가 된다(레벨을 맞추지 않는다).
         */
        static MonsterInstance createMonster( const MonsterCollectorCatalog& catalog, const hashed_string& speciesID, int32 level, DeterministicRandom32& random );
        /** @brief 쓰러뜨린 종의 노력치를 더합니다(능력치 하나당 252, 합 510 에서 멈춥니다). 능력치는 다시 계산합니다. */
        static void addEffortValues( const MonsterCollectorCatalog& catalog, MonsterInstance& inoutMonster, const MonsterSpeciesDef& defeated );
        /** @brief 쓰러뜨려서 받는 경험치 ⌊b × L / 7⌋ 입니다. 트레이너전이면 ×1.5 입니다. */
        static int64 computeXPYield( const MonsterSpeciesDef& defeated, int32 defeatedLevel, bool bTrainer );
        /**
         * @brief 경험치를 더하고 오른 레벨 수를 반환합니다. 레벨마다 능력치와 친밀도를 올리고 그 레벨의 기술을 배우며(슬롯이 차면 막힘 알림),
         *        마지막에 레벨과 친밀도 진화 조건을 확인합니다.
         */
        static int32 addXP( const MonsterCollectorCatalog& catalog, MonsterInstance& inoutMonster, int64 amount, vector<GrowthEvent>& outListEvent );
        /** @brief 기술을 배웁니다. 빈 슬롯이 있으면 거기에, 없으면 @p replaceSlot 을 바꿉니다(−1이면 실패). 이미 아는 기술도 실패합니다. */
        [[nodiscard]] static bool learnMove( const MonsterCollectorCatalog& catalog, MonsterInstance& inoutMonster, const hashed_string& moveID,
                                             int32 replaceSlot = constant::InvalidIndex::kInt32 );
        /** @brief 종을 바꾸고 능력치를 다시 계산하며 새 종이 지금 레벨에 배우는 기술을 배웁니다(개체값, 노력치, 성격, 경험치는 그대로 둡니다). 배웠거나 슬롯이 차 막힌 기술은 @p outListEvent 에 더합니다. */
        [[nodiscard]] static bool evolve( const MonsterCollectorCatalog& catalog, MonsterInstance& inoutMonster, const hashed_string& targetSpeciesID, vector<GrowthEvent>& outListEvent );
        /** @brief HP, PP, 상태이상을 모두 회복합니다(포켓몬 센터). 알은 그대로 둡니다. */
        static void restore( MonsterInstance& inoutMonster );

        static constexpr int32 kInheritedIvCount = 3; ///< 부모에게서 물려받는 개체값 수(포켓몬 X · Y 이후의 기본)
        /**
         * @brief 두 개체의 알입니다(포켓몬 육아집). 알 그룹(`eggGroups`)이 겹치는 종끼리만 되고, 첫 부모 종의 진화 전 형태가 레벨 1 로 태어납니다.
         * @details 개체값 `kInheritedIvCount` 칸은 부모 가운데 하나에게서 받고 나머지는 새로 굴린다. 성격은 부모 하나의 것이다
         *          (한쪽만 진화 막이 물건을 지녔으면 그 부모). 태어날 종의 `_hatchSteps` 가 0 보다 크면 알이다. 맞지 않거나 부모가 알이면 빈 값입니다.
         */
        [[nodiscard]] static optional<MonsterInstance> breed( const MonsterCollectorCatalog& catalog, const MonsterInstance& first, const MonsterInstance& second,
                                                              DeterministicRandom32& random );

    private:
        /** @brief 노력치 여섯 칸의 합입니다(`kMaxEvTotal` 이하가 규칙이다). */
        int32 getEvTotal() const;
        /** @brief 칸 사이 규칙(PP ≤ 최대 PP, 노력치 합, HP ≤ 최대 HP)을 지키는지입니다. 칸마다의 범위는 `PROPERTY( Min · Max )` 가 지킨다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool isStateConsistent() const;
        /** @brief 능력치 하나를 위 공식으로 계산합니다. */
        FUNCTION( TestCallable )
        static int32 computeStat( MonsterStat stat, int32 baseStat, int32 iv, int32 ev, int32 level, int32 naturePercent );
        /** @brief 개체의 능력치를 다시 계산합니다. 최대 HP 가 바뀐 만큼 지금 HP 도 옮깁니다(기절한 개체는 0으로 그대로 둡니다). */
        FUNCTION( TestCallable )
        static void computeStats( const MonsterCollectorCatalog& catalog, MonsterInstance& inoutMonster );
        /**
         * @brief 맞는 첫 진화 분기의 종을 반환합니다. 없으면 빈 이름을 반환합니다.
         * @param context 계기(아이템 · 교환 · 없으면 성장)와 시간대 · 장소. 레벨 · 친밀도는 개체의 값을 씁니다(`EvolutionDef`).
         */
        FUNCTION( TestCallable )
        static hashed_string findEvolution( const MonsterCollectorCatalog& catalog, const MonsterInstance& monster, EvolutionContext context );
    };

    /** @brief 보관한 곳입니다. */
    ENUM()
    enum class MonsterStoragePlace : uint8
    {
        Party = 0,
        Box,
        Full,    ///< 파티도 박스도 가득 찼다
        Refused, ///< 카탈로그에 없는 개체다(`createMonster` 가 거절한 빈 개체 등). 넣으면 세이브가 읽히지 않는다
    };

    /**
     * @class MonsterStorage
     * @brief 파티(최대 6마리)와 박스입니다. 잡은 개체는 파티에 자리가 있으면 파티로, 없으면 박스로 갑니다.
     * @details 파티의 마지막 "싸울 수 있는" 개체는 박스에 맡길 수 없다(전투 불능인 개체만 남는 파티를 막기 위해서다). 카탈로그는 빌려 쓴다.
     */
    REFLECT( Abstract )
    class SW_KIT_API MonsterStorage
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kPartySize = 6;

        /**
         * @brief 빈 파티와 @p boxCapacity 칸의 상자로 만듭니다. 카탈로그는 빌린다.
         * @return @p boxCapacity 가 음수이면 오류를 남기고 빈 값입니다(맞추지 않습니다).
         * @details 기본 생성자가 없고 만들기가 실패할 수 있어서 `make` 로만 만든다: 카탈로그 없는 보관함이 형식으로 없으므로 메서드가 널을 검사하지 않는다.
         */
        [[nodiscard]] static optional<MonsterStorage> make( const MonsterCollectorCatalog& catalog, int32 boxCapacity );

        MonsterStoragePlace add( const MonsterInstance& monster );
        [[nodiscard]] bool  depositToBox( int32 partyIndex );
        [[nodiscard]] bool  withdrawFromBox( int32 boxIndex );
        [[nodiscard]] bool  swapPartyOrder( int32 firstIndex, int32 secondIndex );
        /** @brief 파티를 모두 회복합니다. */
        void restoreParty();
        /**
         * @brief 파티의 알마다 남은 걸음을 하나 줄입니다. 0 이 된 알은 가득 찬 HP 로 태어나 도감에 가진 종으로 적습니다(상자의 알은 그대로입니다).
         * @return 이번 걸음에 태어난 개체 수입니다.
         */
        int32 stepEggs();
        /** @brief 도감에 만난 종으로 적습니다. */
        void markSeen( const hashed_string& speciesID );
        /** @brief 도감에 가진 적 있는 종으로 적습니다(만난 것이기도 하다). `add` 가 부르고, 진화 · 교환처럼 개체의 종이 바뀌는 쪽도 부른다. */
        void  markCaught( const hashed_string& speciesID );
        int32 getSeenCount() const { return static_cast<int32>( _listSeen.size() ); }
        int32 getCaughtCount() const { return static_cast<int32>( _listCaught.size() ); }
        /**
         * @brief 파티와 박스의 개체를 씁니다. 박스 정원은 만들 때 받은 설정이라 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 파티가 6을 넘거나 박스가 정원을 넘거나 카탈로그에 없는 개체이거나 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

        bool                           hasUsableMonster() const;
        const vector<MonsterInstance>& getParty() const { return _listParty; }
        vector<MonsterInstance>&       getParty() { return _listParty; }
        const vector<MonsterInstance>& getBox() const { return _listBox; }

    private:
        MonsterStorage( const MonsterCollectorCatalog& catalog, int32 boxCapacity );

    private:
        PROPERTY( RuntimeState )
        vector<MonsterInstance> _listParty{};
        PROPERTY( RuntimeState )
        vector<MonsterInstance> _listBox{};
        PROPERTY( RuntimeState )
        vector<hashed_string> _listSeen{}; ///< 도감 — 만난 종(종마다 한 번)
        PROPERTY( RuntimeState )
        vector<hashed_string>          _listCaught{}; ///< 도감 — 가진 적 있는 종
        const MonsterCollectorCatalog* _pCatalog;
        PROPERTY( NoSave )
        int32 _boxCapacity; ///< 만들 때 받은 설정이다. 런타임만 읽어 getter 가 없고 테스트는 반사 칸으로 읽는다
    };
} // namespace sw
