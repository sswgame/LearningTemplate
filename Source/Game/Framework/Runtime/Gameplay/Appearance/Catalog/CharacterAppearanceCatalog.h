/**
 * @file CharacterAppearanceCatalog.h
 * @brief 캐릭터 외형 프리셋(`CharacterAppearance`)입니다. 몸 종류, 체형, 얼굴, 꾸미기 값, 장비 구성(세트, 슬롯별 장비, 보이는 장비 덮어쓰기), 소켓 덮어쓰기를 하나로 묶었습니다.
 * @details 부모 프리셋을 지정하고 다른 값만 적는다. 종족 기본, 직업 복장, 개별 NPC 순으로 상속한다. 값 대신 범위나 후보 목록을 적으면 시드로 뽑는다. 무작위 NPC에 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/TagContainer.h"

#include "Game/Framework/Runtime/Base/GameData/CustomizationValueSet.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearancePlacement.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSlotRequest.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/SkinLayerCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    class CustomizationSchemaCatalog;
    class Equipment;
    class EquipmentSetCatalog;
    class SlotCatalog;
    class XMLNode;
    struct XMLSourceText;

    /** @brief 프리셋의 꾸미기 값 하나입니다. 고정 값이거나 범위, 후보 목록입니다. 종류는 스키마가 정합니다. */
    struct CharacterAppearanceValueDef
    {
        vector<hashed_string> _listChoice{}; ///< 고르기와 부착의 후보(하나면 고정)
        vector<float4>        _listColor{};  ///< 색 후보(하나면 고정)
        hashed_string         _parameter{};
        float32               _min{ 0.0f }; ///< 슬라이더 값. [min, max] 에서 뽑으며, 같으면 고정이다
        float32               _max{ 0.0f };
        uint8                 _bHasNumber{ SW_FALSE };
    };

    /** @brief 프리셋 하나입니다. 파일에 적힌 그대로이며 부모와 합치기 전의 상태입니다. */
    REFLECT()
    struct CharacterAppearanceDef
    {
        REFLECT_BODY();
        /** @brief 프리셋의 슬롯 하나입니다. */
        struct SlotDef
        {
            CustomizationValueSet _customization{}; ///< 그 아이템 인스턴스의 꾸미기 값
            vector<hashed_string> _listItem{};      ///< 후보(하나면 고정). 비어 있고 `_bClear` 가 켜져 있으면 슬롯을 비운다
            hashed_string         _slot{};
            hashed_string         _visibleVisual{}; ///< 형상 변경
            hashed_string         _state{};
            float32               _damage{ 0.0f };
            uint8                 _bClear{ SW_FALSE };
        };

        vector<CharacterAppearanceValueDef> _listValue{};
        vector<SlotDef>                     _listSlot{};
        vector<AppearanceSocketOverride>    _listSocketOverride{};
        vector<SkinLayerValue>              _listSkinLayer{}; ///< 피부 층(`<SkinLayer>` — NPC 화장 · 문신). 적으면 부모의 층 목록을 통째로 바꾼다(쌓는 순서가 뜻이다)
        vector<hashed_string>               _listSet{};
        PROPERTY( Name = "bodyType" )
        vector<hashed_string> _listBodyType{}; ///< 후보
        PROPERTY( Name = "bodyShape" )
        vector<hashed_string> _listBodyShape{}; ///< 후보
        PROPERTY( Name = "face" )
        vector<hashed_string> _listFace{}; ///< 후보
        PROPERTY( Name = "body" )
        vector<hashed_string> _listBody{}; ///< 몸 외형(ItemVisual id) 후보
        PROPERTY()
        TagContainer _tags{};
        PROPERTY( Required )
        hashed_string _id{};
        string        _source{}; ///< 읽은 곳(카탈로그 파일 · 프리셋 에셋 id). 카탈로그가 읽을 때 채운다. 같은 id 를 다른 곳에서 다시 읽으면 이것으로 가려 거절한다
        PROPERTY()
        hashed_string _parent{};
        PROPERTY()
        hashed_string _schema{};
        PROPERTY()
        hashed_string _bodyProfile{}; ///< 몸 프로필 id(`*.bodyprofiles.xml` — 지글 · 주름 · 동공 · 체액 · 기본 몸 채널). 비어 있으면 부모의 것
        PROPERTY( Name = "adult", Tooltip = "The character is an adult. Clothing damage, soft body motion and adult-only bodies require true; empty = the parent's" )
        optional<bool> _bAdult{}; ///< 성인인지. 체인 어디에도 적지 않았으면 비어 있다 — 성인 전용 내용을 쓰는 프리셋이면 로드 오류다(기본값으로 채우지 않는다)
    };

    /**
     * @brief 펼친 프리셋입니다. 후보를 모두 뽑고 부모와 합친 구체적인 값이며, 해석기(`ResolvedAppearance`)의 입력입니다.
     * @details `_listSlot` 은 슬롯 테이블의 모든 슬롯을 테이블 순서대로 가진다. 빈 슬롯은 `_itemID` 가 비어 있다.
     */
    struct SW_GAME_API ExpandedAppearance
    {
        CustomizationValueSet            _customization{};
        vector<AppearanceSlotRequest>    _listSlot{};
        vector<AppearanceSocketOverride> _listSocketOverride{};
        vector<SkinLayerValue>           _listSkinLayer{}; ///< 피부 층(화장 · 문신) — 선택이 준다. 프리셋 데이터에는 아직 없다
        TagContainer                     _tags{};
        hashed_string                    _presetID{};
        hashed_string                    _schema{};
        hashed_string                    _bodyType{};
        hashed_string                    _bodyShape{};
        hashed_string                    _face{};
        hashed_string                    _bodyVisual{};
        hashed_string                    _bodyProfile{}; ///< 몸 프로필 id(비어 있으면 없음 — 지글 · 주름 · 동공 · 체액이 쉰다)
        uint32                           _seed{ 0 };

        /** @brief 모든 칸이 같은 사양인지입니다. 같은 사양은 같은 해석을 낸다(`CharacterAppearanceState::setSpec` 이 이것으로 다시 해석을 건너뛴다) — 칸을 더하면 여기에도 더한다. */
        bool operator==( const ExpandedAppearance& other ) const
        {
            return _customization == other._customization && _listSlot == other._listSlot && _listSocketOverride == other._listSocketOverride && _listSkinLayer == other._listSkinLayer &&
                   _tags.getTags() == other._tags.getTags() && _presetID == other._presetID && _schema == other._schema && _bodyType == other._bodyType && _bodyShape == other._bodyShape &&
                   _face == other._face && _bodyVisual == other._bodyVisual && _bodyProfile == other._bodyProfile && _seed == other._seed;
        }

        AppearanceSlotRequest*       findSlot( const hashed_string& slot );
        const AppearanceSlotRequest* findSlot( const hashed_string& slot ) const;
        /**
         * @brief @p equipment 의 슬롯을 이 사양에 덮어씁니다. 아이템, 인스턴스 상태(꾸미기, 피해, 떨어진 부품), 숨김을 반영하고, 형상 변경과 외형 상태는 그대로 둡니다.
         * @details 피해는 맞은 피해와 닳은 내구도(1 - 내구도 / 최대) 중 큰 쪽이다. 장비에 없는 슬롯은 비운다.
         */
        void applyEquipment( const Equipment& equipment );
    };

    /**
     * @class CharacterAppearanceCatalog
     * @brief `<CharacterAppearanceCatalog><CharacterAppearance id="Soldier" parent="HumanBase" schema="Human" bodyType="Male" bodyShape="Average,Heavy" face="face_a"
     *        body="body_male" tags="Faction.Army">` 아래의 `<Value>`, `<Equip>`, `<SocketOverride>` 를 읽습니다.
     */
    class SW_GAME_API CharacterAppearanceCatalog
    {
    public:
        [[nodiscard]] bool load( const XMLNode& root, ValidationContext& context, const XMLSourceText& source );
        /**
         * @brief `<CharacterAppearance>` 원소 하나(프리셋 에셋 파일 `*.appearance.xml` 의 루트)를 읽어 더합니다.
         * @details 같은 id 가 같은 출처(@p source)에서 왔으면 바꾸고(에디터가 다시 내보낸 파일), 다른 출처면 `GameDataXML.DuplicateID` 오류(먼저 정의한 파일 이름이 든다)를 남기고 먼저 것을 둔다.
         *          읽기 규칙은 카탈로그 파일의 원소와 같다. 오류는 @p context 에 남기고 그 프리셋은 더하지 않는다.
         */
        [[nodiscard]] bool loadPresetFromNode( const XMLNode& presetNode, ValidationContext& context, const XMLSourceText& source );
        /**
         * @brief @p def 를 @p outNode(`<CharacterAppearance>` 원소)에 씁니다. `loadPresetFromNode` 가 같은 값으로 다시 읽는 형식입니다(읽기와 쓰기가 이 파일 한곳에 있다).
         * @details 슬롯의 아이템 인스턴스 꾸미기 값은 종류(슬라이더, 색)를 값만으로 알 수 없어 쓰지 않는다. 그런 슬롯이 있으면 대상이 슬롯 이름인 오류를 돌려준다(조용히 버리지 않는다).
         */
        [[nodiscard]] static expected<void> writePresetToNode( const CharacterAppearanceDef& def, const XMLNode& outNode );

        const CharacterAppearanceDef*         findPreset( const hashed_string& id ) const { return _presetCatalog.find( id ); }
        const vector<CharacterAppearanceDef>& getPresets() const { return _presetCatalog.getAll(); }

        /**
         * @brief 부모 체인을 루트부터 합칩니다. 값은 이름별, 슬롯은 슬롯별, 소켓은 이름별로 아래쪽이 덮어씁니다. 세트는 쌓이고 태그는 합쳐집니다.
         * @details 알 수 없는 부모이거나 순환이면 false 이다. 로드 검사가 이런 데이터를 막는다. @p outListChain 은 합친 체인(루트부터)이다 — 부르는 쪽이 층마다 다시 도는 데 쓴다(체인을 두 번 모으지 않는다).
         */
        [[nodiscard]] bool mergeChain( const hashed_string& id, CharacterAppearanceDef& outMerged, vector<const CharacterAppearanceDef*>& outListChain ) const;

        /**
         * @brief 프리셋을 펼칩니다. 후보를 @p seed 로 뽑고(키마다 따로 섞으므로 매개변수를 하나 더해도 다른 값이 바뀌지 않음), 세트를 슬롯에 풀고,
         *        슬롯별 장비를 덮어씁니다. 레이어마다 세트, 슬롯 순서로 처리하므로 아래 레이어의 세트가 위 레이어의 슬롯을 덮습니다. 결정적이어서 같은 데이터와 같은 시드이면 같은 결과가 나옵니다.
         */
        [[nodiscard]] bool expand( const hashed_string& id, uint32 seed, const SlotCatalog& slotTable, const EquipmentSetCatalog& sets, const CustomizationSchemaCatalog& schemas,
                                   ExpandedAppearance& outSpec ) const;

        /** @brief 시드와 키로 [0, count) 에서 하나를 뽑습니다. */
        static uint32 pickIndex( uint32 seed, uint64 keyHash, uint32 count );
        /** @brief 시드와 키로 [0, 1] 에서 하나를 뽑습니다. */
        static float32 pickUnit( uint32 seed, uint64 keyHash );

    private:
        /** @brief 부모 체인을 루트부터 모읍니다. 알 수 없는 부모이거나 순환이면 false 입니다. */
        [[nodiscard]] bool collectChain( const hashed_string& id, vector<const CharacterAppearanceDef*>& outListChain ) const;
        void               clear() { _presetCatalog.clear(); }

    private:
        GameCatalog<CharacterAppearanceDef> _presetCatalog{};
    };
} // namespace sw
