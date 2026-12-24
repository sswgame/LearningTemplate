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

        PROPERTY( HandRead, Name = "items" )
        vector<hashed_string> _listItem{}; ///< `items="a,b"` — 이름 목록은 손으로 푼다
        PROPERTY( Required )
        hashed_string _slot{};
    };
} // namespace sw

namespace sw
{
    /** @brief 몸 종류 변형입니다. 같은 슬롯의 조각을 바꿉니다. */
    REFLECT()
    struct SW_GAME_API EquipmentSetVariantDef
    {
        REFLECT_BODY();

        vector<EquipmentSetPieceDef> _listPiece{};
        PROPERTY( Required )
        hashed_string _bodyType{};
    };
} // namespace sw

namespace sw
{
    /** @brief 세트 효과 한 줄(`<Bonus pieces effects/>`)입니다. 조각을 `pieces` 개 이상 끼면 `effects` 가 걸린다. 여러 줄이면 채운 것이 모두 걸린다. */
    REFLECT()
    struct SW_GAME_API EquipmentSetBonusDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "effects" )
        vector<CatalogKey<AbilityEffectDef>> _listEffect{}; ///< 어빌리티 카탈로그의 지속 이펙트 id(`effects="a,b"`)
        PROPERTY( Required, Min = 1 )
        int32 _pieces{ 1 };
    };
} // namespace sw

namespace sw
{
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

    /** @brief 세트 완성 표현(`<Complete visual slots/>`)의 칸입니다. 슬롯 목록은 손으로 푼다. */
    REFLECT()
    struct SW_GAME_API EquipmentSetCompleteParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _visual{};
        PROPERTY( HandRead, Name = "slots" )
        vector<hashed_string> _listSlot{}; ///< `slots="a,b"` — 이름 목록은 카탈로그가 손으로 푼다
    };
} // namespace sw

namespace sw
{
    /**
     * @class EquipmentSetCatalog
     * @brief `<EquipmentSetCatalog><Set id="Recon"><Piece slot="Head" items="recon_helmet"/><Variant bodyType="Female"><Piece slot="Body" items="recon_vest_f"/></Variant>
     *        <Complete visual="recon_full" slots="Head,Body"/><Bonus pieces="2" effects="GE_Recon"/></Set><Exclusive items="ring_a,ring_b"/></EquipmentSetCatalog>` 형식으로 읽습니다.
     * @details 장착 조건(`Equipment`)에는 `IEquipmentSetLookup` 으로 세트 정보를 넘겨 준다. 소유권은 넘기지 않는다. 함께 끼면 생기는 시너지도 조각 몇 개짜리 세트의 `<Bonus>` 다.
     *          `<Exclusive>` 의 아이템은 둘 이상을 함께 낄 수 없다.
     */
    class SW_GAME_API EquipmentSetCatalog : public IEquipmentSetLookup
    {
    public:
        /** @brief @p source 는 그 파일의 경로와 원문이다(`SlotCatalog::load`). */
        [[nodiscard]] bool load( const XMLNode& root, ValidationContext& context, const XMLSourceText& source );
        void               clear()
        {
            _setCatalog.clear();
            _listExclusive.clear();
        }

        const EquipmentSetDef*               findSet( const hashed_string& id ) const { return _setCatalog.find( id ); }
        const vector<EquipmentSetDef>&       getSets() const { return _setCatalog.getAll(); }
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
        void                 collectBonusEffects( const vector<EquipmentSlot>& listSlot, const hashed_string& bodyType, vector<EquipmentWornEffect>& outListEffect ) const override;

    private:
        GameCatalog<EquipmentSetDef>  _setCatalog{};
        vector<vector<hashed_string>> _listExclusive{}; ///< 함께 낄 수 없는 아이템 묶음
    };
} // namespace sw
