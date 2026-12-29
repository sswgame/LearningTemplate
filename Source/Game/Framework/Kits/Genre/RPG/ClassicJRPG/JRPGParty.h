/**
 * @file JRPGParty.h
 * @brief JRPG 파티입니다. 멤버(직업, 레벨, 능력치, HP/MP, 내공, 배운 주문, 비급 숙련, 장비), 전직(레벨 1로 돌아가고 능력치는 절반이 되며 주문은 유지, DQ3),
 *        경험치와 골드 분배, 여관(살아 있는 멤버 회복)과 교회(부활), 지갑과 인벤토리(기반 ShopManager 와 그대로 함께 씀)를 관리합니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LevelProgress.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{

    class Archive;
    class Inventory;
    class ItemCatalog;
    class Wallet;

    /** @brief 비급 하나의 숙련입니다. */
    REFLECT()
    struct JRPGSkillBookProgress
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _manualID{};
        PROPERTY( Min = 0 )
        int32 _proficiency{ 0 };
    };

    /** @brief 파티 멤버 하나입니다. 장비만 리플렉션 밖이다 — 파티 본문이 낀 칸을 `Equipment::serializeWorn` 으로 싣는다. */
    REFLECT()
    struct SW_KIT_API JRPGMember
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        hashed_string _classID{};
        PROPERTY()
        hashed_string _subClassID{}; ///< 부직업. 비면 없음. 부직업이 익힌 주문과 기본 공격 피해 유형을 함께 쓴다(옥토패스)
        PROPERTY()
        vector<hashed_string> _listPassive{}; ///< 배워서 끼운 패시브(영구 숙련은 `JRPGStoryProgress` 가 갖고, 판을 열 때 · 끼울 때 여기로 옮긴다)
        PROPERTY()
        string _name{};
        PROPERTY()
        vector<hashed_string> _listSpell{}; ///< 배운 주문(전직해도 남는다)
        PROPERTY()
        vector<JRPGSkillBookProgress> _listManual{};
        optional<Equipment>           _equipment{}; ///< 리플렉션이 멤버를 기본 생성하므로 비어 시작한다. 파티가 멤버를 들일 때(`addMember` · 읽기) 카탈로그와 함께 만든다
        PROPERTY()
        LevelProgress _level{};
        PROPERTY( Min = 0 )
        int32 _arrStat[kEnumCount<JRPGStat>]{}; ///< `JRPGStat` 마다 하나. `EnumArray` 는 리플렉션이 맵으로 보아 상태 바이트에 실리지 않는다
        PROPERTY( Min = 0 )
        int32 _hp{ 1 };
        PROPERTY( Min = 0 )
        int32 _mp{ 0 };
        PROPERTY( Min = 0 )
        int32 _inner{ 0 }; ///< 내공 게이지(무협 옵션)
        PROPERTY()
        vector<NamedCount> _listPastClass{}; ///< 거쳐 온 직업마다 도달한 레벨(전직 요건)

        /** @brief 장비입니다. 파티 밖에서 만든 멤버처럼 아직 만들지 않았으면 오류를 남기고 멈춥니다. */
        const Equipment& requireEquipment() const { return _equipment.value( SW_FUNCTION_SIGNATURE ); }
        Equipment&       requireEquipment() { return _equipment.value( SW_FUNCTION_SIGNATURE ); }
        bool             isAlive() const { return _hp > 0; }
        int32            getStat( JRPGStat stat ) const { return _arrStat[static_cast<size_t>( stat )]; }
        bool             hasLearnedSpell( const hashed_string& spellID ) const;
        /** @brief 비급 숙련을 반환합니다. 배우지 않았으면 비어 있습니다. */
        optional<int32> findProficiency( const hashed_string& manualID ) const;
        /** @brief 읽은 멤버가 카탈로그의 id 만 가리키고 칸 사이 값이 맞는지입니다(최대 초과, 겹친 주문 · 비급, 곡선을 넘는 레벨을 거절합니다). 칸마다의 하한은 읽을 때 `PROPERTY( Min )` 이 본다. */
        [[nodiscard]] bool isStateValid( const JRPGCatalog& catalog ) const;
    };

    /** @brief 전직 결과입니다. */
    ENUM()
    enum class JRPGClassChangeResult : uint8
    {
        Ok = 0,
        UnknownMember,
        UnknownClass,
        SameClass,
        LevelTooLow,
        MissingItem,
        Dead,
        MissingRequirement, ///< 직업의 선행 직업 레벨이 모자란다
    };

    /** @brief 파티에서 일어난 일입니다. */
    struct JRPGPartyEvent
    {
        ENUM()
        enum class Type : uint8
        {
            LevelUp = 0,       ///< `_value` 는 새 레벨
            LearnedSpell,      ///< `_id` 는 주문
            TechniqueUnlocked, ///< `_id` 는 초식
            ClassChanged,      ///< `_id` 는 새 직업
            ExpGained,         ///< `_value` 는 받은 경험치
            Rested,            ///< 여관에서 쉬었다. `_value` 는 낸 돈
            Revived,           ///< 교회에서 부활했다. `_value` 는 낸 돈
        };
        hashed_string   _id{};
        optional<int32> _memberIndex{};
        int32           _value{ 0 };
        Type            _type{ Type::LevelUp };
    };

    /** @brief 파티가 낀 장비(아이템의 `<Stats>`)에서 읽는 능력치의 이름입니다. */
    struct JRPGGearStat
    {
        static constexpr utf8 kAttack[]      = "attack";
        static constexpr utf8 kDefense[]     = "defense";
        static constexpr utf8 kGuardWindow[] = "guardWindow"; ///< 막기 타이밍 창 배율(1 에 더한다)
    };

    /**
     * @class JRPGParty
     * @brief 멤버 최대 4명과 지갑, 인벤토리를 관리합니다. 카탈로그 둘은 빌려 씁니다.
     * @details 공격력은 힘에 장비 `JRPGGearStat::kAttack` 을 더한 값이고, 방어력은 체력 / 2 에 장비 `kDefense` 를 더한 값이다(장비는 기반 `Equipment` 를 쓰며 아이템의 `<Stats attack="12"/>` 로 정한다).
     *          경험치 분배는 DQ 식이다. 살아 있는 멤버 수로 나눈 몫(내림)을 각자 받고, 골드는 지갑에 그대로 들어간다.
     */
    REFLECT( Abstract )
    class SW_KIT_API JRPGParty
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kMaxMembers          = 4;
        static constexpr int32 kInnerMax            = 100;
        static constexpr int32 kClassChangeMinLevel = 20; ///< DQ3 다마 신전의 최소 레벨

        /**
         * @brief 새 파티를 만듭니다. 카탈로그 둘, 파티 가방(전직 아이템)과 지갑(골드 보상 · 여관 · 교회)을 빌립니다 — 모두 파티보다 오래 살아야 합니다.
         * @details 카탈로그 없는 파티가 형식으로 없으므로 기본 생성자가 없고 메서드가 널을 검사하지 않는다(`REFLECT( Abstract )` — 빌린 참조를 리플렉션이 만들지 않는다).
         */
        JRPGParty( const JRPGCatalog& catalog, const ItemCatalog& itemCatalog, Inventory& inventory, Wallet& wallet, string_view equipLayout = "Weapon,Armor,Shield,Helmet,Accessory" );
        /** @brief 멤버를 추가합니다(직업의 레벨 1 능력치에서 @p level 까지 성장시킵니다). 멤버 인덱스를 반환하고, 추가하지 못하면(빈 id, 겹친 id, 모르는 직업, 정원) 이유를 돌려줍니다. */
        [[nodiscard]] expected<int32> addMember( const hashed_string& memberID, string_view name, const hashed_string& classID, int32 level = 1 );
        /**
         * @brief 전직합니다(DQ3). 레벨 1과 경험치 0으로 돌아가고, 능력치는 지금의 절반이 되며(내림, 최대 HP 는 1 이상), 배운 주문은 남습니다.
         * @param minLevel 전직할 수 있는 최소 레벨
         */
        JRPGClassChangeResult changeClass( int32 memberIndex, const hashed_string& classID, int32 minLevel = kClassChangeMinLevel );
        /** @brief 부직업을 정합니다. 본직업과 같으면 `SameClass` 이고, 전직 아이템과 선행 직업 조건은 전직과 같이 봅니다. 능력치와 레벨은 그대로입니다. */
        JRPGClassChangeResult setSubClass( int32 memberIndex, const hashed_string& classID );
        /** @brief 끼운 패시브를 갈아 끼웁니다(숙련 · 비용 상한은 `PassiveLoadout` 이 본다). */
        void setPassive( int32 memberIndex, const vector<hashed_string>& listPassiveID );
        /** @brief 전투를 마칠 때 숙련이 오르는 패시브입니다(낀 장비 · 본직업 · 부직업이 주는 것). */
        void collectTrainingPassive( int32 memberIndex, vector<hashed_string>& outListPassive ) const;
        /** @brief 효과가 나는 패시브(낀 장비가 주는 것과 배워 끼운 것) 가운데 @p effect 인 것의 `_value` 합입니다. 같은 패시브는 한 번만 셉니다. */
        float32 sumPassive( int32 memberIndex, JRPGPassiveEffect effect ) const;
        /** @brief 전투 보상을 나눕니다. 살아 있는 멤버가 경험치를 똑같이 나눠 받고(나머지는 버림), 골드는 지갑으로 갑니다. 한 멤버가 받은 경험치를 반환합니다. */
        int64 distributeRewards( int64 exp, int64 gold );
        /** @brief 여관을 씁니다. 살아 있는 멤버 수 × @p pricePerMember 를 내고 HP 와 MP 를 채웁니다. 쓰러진 멤버는 그대로 두며, 돈이 모자라면 false 를 반환합니다. */
        [[nodiscard]] bool restAtInn( int64 pricePerMember );
        /** @brief 교회를 씁니다. 레벨 × @p pricePerLevel 을 내고 쓰러진 멤버를 HP 가득 살립니다. */
        [[nodiscard]] bool reviveAtChurch( int32 memberIndex, int64 pricePerLevel );
        /** @brief 비급 숙련을 더하고 새로 열린 초식을 알립니다. 익히지 않은 비급이거나 0 이하이면 아무것도 하지 않습니다. */
        void addProficiency( int32 memberIndex, const hashed_string& manualID, int32 amount );
        void pollEvents( vector<JRPGPartyEvent>& outListEvent );
        /**
         * @brief 멤버(직업, 이름, 주문, 비급 숙련, 장비 아이템 인스턴스, 레벨, 능력치, HP/MP, 내공)를 씁니다. 가방과 지갑은 빌려 온 것이라 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 모르는 직업이나 아이템이거나, 지금 슬롯 구성에 낄 수 없는 장비가 있거나, 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다(카탈로그와 슬롯 구성은 만들 때 받은 것입니다).
         */
        SW_DECLARE_STATE_IO();

        /** @brief 이 주문이나 초식을 쓸 수 있는지 반환합니다(배웠거나, 비급 숙련이 그 단계에 닿았으면 true 입니다). */
        bool                          canUseSpell( int32 memberIndex, const hashed_string& spellID ) const;
        bool                          isTechniqueUnlocked( int32 memberIndex, const hashed_string& techniqueID ) const;
        int32                         computeAttack( int32 memberIndex ) const;
        int32                         computeDefense( int32 memberIndex ) const;
        int32                         countAlive() const;
        [[nodiscard]] optional<int32> findMemberIndex( const hashed_string& memberID ) const;

        /** @brief 장비의 `guardWindow` 를 더한 누르는 창 배율(1 이상)입니다. 없는 멤버는 1 입니다. */
        float32           computeGuardWindowScale( int32 memberIndex ) const;
        int32             getMemberCount() const { return static_cast<int32>( _listMember.size() ); }
        const JRPGMember& getMember( int32 memberIndex ) const { return _listMember[static_cast<size_t>( memberIndex )]; }
        JRPGMember&       getMember( int32 memberIndex ) { return _listMember[static_cast<size_t>( memberIndex )]; }

    private:
        void growOneLevel( int32 memberIndex, const JRPGClassDef& classDef );
        void learnSpellsAtLevel( int32 memberIndex, const JRPGClassDef& classDef, int32 level );
        /** @brief 숙련이 ( @p before , @p after ] 로 지나간 단계의 초식이 열렸음을 알립니다. */
        void pushUnlockedTechniques( int32 memberIndex, const JRPGSkillBookDef& manual, int32 before, int32 after );
        void pushEvent( JRPGPartyEvent::Type type, optional<int32> memberIndex, int32 value, const hashed_string& id = hashed_string{} );
        /** @brief 경험치를 더하고 오른 레벨 수를 반환합니다. 레벨마다 직업 성장치를 더하고 그 레벨의 주문을 배웁니다. */
        FUNCTION( TestCallable )
        int32 addXP( int32 memberIndex, int64 amount );
        /** @brief 비급을 익힙니다(숙련 0). 첫 단계가 0이면 그 초식이 열립니다. */
        FUNCTION( TestCallable )
        void learnSkillBook( int32 memberIndex, const hashed_string& manualID );

    private:
        PROPERTY( RuntimeState )
        vector<JRPGMember> _listMember{};
        PROPERTY( NoSave )
        NotificationBuffer<JRPGPartyEvent> _eventBuffer;
        PROPERTY( NoSave )
        string             _equipLayout;
        const JRPGCatalog* _pCatalog;
        const ItemCatalog* _pItemCatalog;
        Inventory*         _pInventory; ///< 플레이어 가방(빌려 온 것)
        Wallet*            _pWallet;    ///< 빌려 온 지갑(골드)
    };
} // namespace sw
