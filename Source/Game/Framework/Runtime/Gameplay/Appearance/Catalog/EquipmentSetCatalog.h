/**
 * @file EquipmentSetCatalog.h
 * @brief 장비 세트입니다. 슬롯별 장비 목록(한 번에 입힘), 몸 종류(성별, 종족)별 변형, 세트를 모두 갖추면 한 외형으로 바꾸는 "세트 완성 표현", 조각 수 효과, 함께 못 끼는 조합을 담습니다.
 * @details 효과의 수치는 어빌리티 카탈로그의 이펙트가 갖고 여기는 그 id 만 적는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Runtime/Base/GameData/CountTierUtil.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/EquipmentCondition.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    class XMLNode;
    struct XMLSourceText;
    struct AbilityEffectDef;

    /** @brief 세트 조각입니다. 슬롯 하나와, 그 슬롯에서 조각으로 인정하는 아이템 목록을 담습니다. 목록의 첫 아이템이 세트를 입힐 때 고르는 아이템입니다. */
    REFLECT()
    struct SW_GAME_API EquipmentSetPieceDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "items" )
        vector<hashed_string> _listItem{}; ///< `items="a,b"`
        PROPERTY( Required )
        hashed_string _slot{};
    };

    /** @brief 몸 종류 변형입니다. 같은 슬롯의 조각을 바꿉니다. */
    REFLECT()
    struct SW_GAME_API EquipmentSetVariantDef
    {
        REFLECT_BODY();

        vector<EquipmentSetPieceDef> _listPiece{};
        PROPERTY( Required )
        hashed_string _bodyType{};
    };

    /** @brief 세트 효과 한 줄(`<Bonus count effects/>`)입니다. 조각을 `count` 개 이상 끼면 `effects` 가 걸린다(`CountTierUtil`). */
    REFLECT()
    struct SW_GAME_API EquipmentSetBonusDef : public CountTierDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "effects" )
        vector<CatalogKey<AbilityEffectDef>> _listEffect{}; ///< 어빌리티 카탈로그의 지속 이펙트 id(`effects="a,b"`)
    };

    /** @brief 세트 하나입니다. */
    REFLECT()
    struct SW_GAME_API EquipmentSetDef
    {
        REFLECT_BODY();

        vector<EquipmentSetPieceDef>   _listPiece{};
        vector<EquipmentSetVariantDef> _listVariant{};
        vector<EquipmentSetBonusDef>   _listBonus{};
        vector<hashed_string>          _listCompleteSlot{}; ///< 세트 완성 표현이 대신하는 슬롯(첫 슬롯이 그 외형을 가진다)
        PROPERTY( Required )
        hashed_string _id{};
        hashed_string _completeVisual{}; ///< 세트 완성 표현의 외형. 비어 있으면 없음(`<Complete visual slots>`)
    };

    /**
     * @brief 태그 수 효과(`<TagSet tag="Engraving.Flame"><Bonus count effects/></TagSet>`)입니다. 낀 장비 가운데 그 태그(하위 태그 포함)를 단 것의 수로 단계가 걸립니다(스컬의 각인).
     * @details 조각 목록이 없어 `<Set>` 에 넣지 않았다 — `<Set>` 은 조각이 필수이고 외형 · 프리셋 · 장착 조건이 조각 목록으로 읽는다. 단계 줄은 세트와 같은 `<Bonus>` 다.
     *          끼운 아이템(보석)의 태그는 세지 않는다. 단계의 개수가 낄 수 있는 수를 넘거나 겹치면 읽기 오류다(`AppearanceDatabase` 가 칸 표 · 아이템 표와 대조한다).
     */
    REFLECT()
    struct SW_GAME_API EquipmentTagSetDef
    {
        REFLECT_BODY();

        vector<EquipmentSetBonusDef> _listBonus{};
        PROPERTY( Required )
        TagID _tag{};
    };

    /** @brief 세트 완성 표현(`<Complete visual slots/>`)의 칸입니다. */
    REFLECT()
    struct SW_GAME_API EquipmentSetCompleteParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _visual{};
        PROPERTY( Name = "slots" )
        vector<hashed_string> _listSlot{}; ///< `slots="a,b"`
    };

    /**
     * @class EquipmentSetCatalog
     * @brief `<EquipmentSetCatalog><Set id="Recon"><Piece slot="Head" items="recon_helmet"/><Variant bodyType="Female"><Piece slot="Body" items="recon_vest_f"/></Variant>
     *        <Complete visual="recon_full" slots="Head,Body"/><Bonus count="2" effects="GE_Recon"/></Set><Exclusive items="ring_a,ring_b"/>
     *        <TagSet tag="Engraving.Flame"><Bonus count="2" effects="GE_Flame"/></TagSet></EquipmentSetCatalog>` 형식으로 읽습니다.
     * @details 장착 조건(`Equipment`)에는 `IEquipmentSetLookup` 으로 세트 정보를 넘겨 준다. 소유권은 넘기지 않는다. 함께 끼면 생기는 시너지도 조각 몇 개짜리 세트의 `<Bonus>` 다.
     *          `<Exclusive>` 의 아이템은 둘 이상을 함께 낄 수 없다. `<TagSet>` 은 낀 장비의 태그 수로 거는 단계다(`EquipmentTagSetDef`).
     */
    class SW_GAME_API EquipmentSetCatalog : public IEquipmentSetLookup
    {
    public:
        /** @brief @p source 는 그 파일의 경로와 원문이다(`SlotCatalog::load`). */
        [[nodiscard]] bool load( const XMLNode& root, ValidationContext& context, const XMLSourceText& source );

        const EquipmentSetDef*               findSet( const hashed_string& id ) const { return _setCatalog.find( id ); }
        const vector<EquipmentSetDef>&       getSets() const { return _setCatalog.getAll(); }
        const vector<EquipmentTagSetDef>&    getTagSets() const { return _listTagSet; }
        const vector<vector<hashed_string>>& getExclusiveGroups() const { return _listExclusive; }
        /** @brief @p bodyType 의 조각 목록입니다. 기본 조각에 몸 변형을 슬롯별로 덮어쓴 결과입니다. */
        void computePieces( const EquipmentSetDef& def, const hashed_string& bodyType, vector<EquipmentSetPieceDef>& outListPiece ) const;

        /**
         * @brief 슬롯에서 아이템을 찾는 함수(@p findItemInSlot( slot ) → 아이템 id, 비어 있으면 없음)로 조각 수를 셉니다. 외형 해석과 장착 조건이 같은 계산을 씁니다.
         */
        template <typename TFindItem>
        EquipmentSetProgress computeProgressWith( const EquipmentSetDef& def, const hashed_string& bodyType, TFindItem&& findItemInSlot ) const
        {
            vector<EquipmentSetPieceDef> listPiece;
            computePieces( def, bodyType, listPiece );
            EquipmentSetProgress progress;
            progress._totalCount = static_cast<int32>( listPiece.size() );
            for ( const EquipmentSetPieceDef& piece : listPiece )
            {
                const hashed_string itemID = findItemInSlot( piece._slot );
                if ( itemID.empty() )
                    continue;
                for ( const hashed_string& pieceItem : piece._listItem )
                {
                    if ( pieceItem == itemID )
                    {
                        ++progress._equippedCount;
                        break;
                    }
                }
            }
            return progress;
        }

        bool                 hasSet( const hashed_string& setID ) const override { return findSet( setID ) != nullptr; }
        EquipmentSetProgress computeProgress( const hashed_string& setID, const vector<EquipmentSlot>& listSlot, const hashed_string& bodyType ) const override;
        void                 collectSetItems( const hashed_string& setID, vector<hashed_string>& outListItemID ) const override;
        bool                 isExclusive( const hashed_string& itemA, const hashed_string& itemB ) const override;
        void                 collectBonusEffects( const vector<EquipmentSlot>& listSlot, const hashed_string& bodyType, const ItemCatalog& catalog, vector<EquipmentWornEffect>& outListEffect ) const override;

    private:
        void clear()
        {
            _setCatalog.clear();
            _listExclusive.clear();
            _listTagSet.clear();
        }

    private:
        GameCatalog<EquipmentSetDef>  _setCatalog{};
        vector<vector<hashed_string>> _listExclusive{}; ///< 함께 낄 수 없는 아이템 묶음
        vector<EquipmentTagSetDef>    _listTagSet{};    ///< 태그 수 효과(`<TagSet>`, 태그마다 하나)
    };
} // namespace sw
