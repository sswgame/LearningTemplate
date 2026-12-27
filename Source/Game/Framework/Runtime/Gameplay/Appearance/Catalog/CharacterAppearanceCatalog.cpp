#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CharacterAppearanceCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CustomizationSchemaDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/EquipmentSetCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/SlotCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ResolvedAppearance.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 프리셋의 `<Value>` 의 칸입니다. `value` · `min` + `max` · `option` · `color` 중 정확히 하나를 적는다(읽기가 본다). */
    REFLECT()
    struct CharacterAppearanceValueParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "option" )
        vector<hashed_string> _listOption{}; ///< 후보(`option="a,b"`)
        PROPERTY( Name = "color" )
        vector<float4> _listColor{}; ///< 후보(`color="r g b a; r g b a"`)
        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY()
        optional<float32> _value{};
        PROPERTY()
        optional<float32> _min{};
        PROPERTY()
        optional<float32> _max{};
    };

    /** @brief `<Equip>` 안의 `<Value>`(아이템 인스턴스의 꾸미기 값)의 칸입니다. `value` · `color` · `option` 중 정확히 하나를 적는다(읽기가 본다). */
    REFLECT()
    struct CharacterAppearanceItemValueParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY()
        optional<float32> _value{};
        PROPERTY()
        optional<float4> _color{};
        PROPERTY()
        optional<hashed_string> _option{};
    };

    /** @brief `<Equip>` 의 칸입니다. `set` 과 `slot` 중 하나를 적고(읽기가 본다), 나머지 칸은 `slot` 의 것입니다. */
    REFLECT()
    struct CharacterAppearanceEquipParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "item" )
        vector<hashed_string> _listItem{}; ///< 후보(하나면 고정)
        PROPERTY()
        hashed_string _set{};
        PROPERTY()
        optional<hashed_string> _slot{};
        PROPERTY()
        hashed_string _visible{}; ///< 형상 변경 외형
        PROPERTY()
        hashed_string _state{};
        PROPERTY( Min = 0, Max = 1 )
        float32 _damage{ 0.0f };
        PROPERTY()
        bool _bClear{ false }; ///< 부모가 채운 슬롯을 비운다. `item` 과 함께 적지 않는다
    };

    namespace
    {
        struct CharacterAppearanceCatalogInternal
        {
            static constexpr uint32 kVariationSalt = 0x68e31da4u; ///< 겉모습 변주 굴림을 열쇠마다 가르는 값

            // 뽑기 키: 슬롯이나 매개변수 이름 해시와 섞어서 키마다 다른 난수열을 쓴다.
            static constexpr uint64 kKeyBodyType  = 0x51ed2701a3c1b5e7ull;
            static constexpr uint64 kKeyBodyShape = 0x8b1f0e3d77c2a941ull;
            static constexpr uint64 kKeyFace      = 0x2c64f3a9d05be813ull;
            static constexpr uint64 kKeyBody      = 0xe7a90c4b6612f3d5ull;
            static constexpr uint64 kKeySlot      = 0x9d3b5c7e1f2a4068ull;

            /** @brief 64 비트 뽑기 키를 32 비트로 접습니다(위 절반을 섞어 아래 절반과 XOR 한다). */
            static uint32 foldKey( uint64 keyHash ) { return static_cast<uint32>( keyHash ) ^ RandomMix::mix32( static_cast<uint32>( keyHash >> 32 ) ); }

            static void readValue( const XMLNode& node, CharacterAppearanceDef& inoutDef, ValidationContext& context, const XMLSourceText& source )
            {
                auto [params, bRead] = GameDataXML::readLeafDef<CharacterAppearanceValueParams>( node, source, context );
                if ( bRead == false )
                    return; // 빠진 이름 · 깨진 값은 위 읽기가 보고서에 남겼다
                CharacterAppearanceValueDef value;
                value._parameter  = params._name;
                value._listOption = params._listOption;
                value._listColor  = params._listColor;
                // 고정값이면 min = max = value 이다. 구간은 두 끝을 함께 적고, 고정값과 섞지 않는다.
                value._min                   = params._min.value_or( params._value.value_or( 0.0f ) );
                value._max                   = params._max.value_or( params._value.value_or( 0.0f ) );
                const bool  bRangeGiven      = params._min.has_value() || params._max.has_value();
                const bool  bRangeIncomplete = params._min.has_value() != params._max.has_value();
                const int32 shapeCount       = ( params._value.has_value() ? 1 : 0 ) + ( bRangeGiven ? 1 : 0 ) + ( value._listOption.empty() ? 0 : 1 ) + ( value._listColor.empty() ? 0 : 1 );
                value._bHasNumber            = params._value.has_value() || bRangeGiven ? SW_TRUE : SW_FALSE;
                const bool bBadRange         = bRangeIncomplete || value._max < value._min;
                if ( shapeCount != 1 || bBadRange )
                {
                    context.addError( "Appearance.PresetValueShape", "%#: preset '%#' <Value name='%#'> needs exactly one of value / min+max / option / color", source._path, inoutDef._id.c_str(), value._parameter.c_str() );
                    return;
                }
                (void)GameDataXML::addUnique<&CharacterAppearanceValueDef::_parameter>( value, node, source, context, inoutDef._listValue, inoutDef._id.c_str() ); // 두 번 적은 값은 오류로 남는다
            }

            static void readItemValue( const XMLNode& node, CharacterAppearanceSlotDef& inoutSlot, ValidationContext& context, const XMLSourceText& source, const hashed_string& presetID )
            {
                auto [params, bRead] = GameDataXML::readLeafDef<CharacterAppearanceItemValueParams>( node, source, context );
                if ( bRead == false )
                    return; // 빠진 이름 · 깨진 값은 위 읽기가 보고서에 남겼다
                const int32 shapeCount   = ( params._value.has_value() ? 1 : 0 ) + ( params._color.has_value() ? 1 : 0 ) + ( params._option.has_value() ? 1 : 0 );
                const bool  bEmptyOption = params._option.has_value() && params._option->empty();
                if ( shapeCount != 1 || bEmptyOption )
                {
                    context.addError( "Appearance.PresetItemValueShape", "%#: preset '%#' slot '%#' item value '%#' needs exactly one of value / color / option", source._path, presetID.c_str(), inoutSlot._slot.c_str(),
                                      params._name.c_str() );
                }
                else if ( params._option.has_value() )
                {
                    inoutSlot._customization.setOption( params._name, *params._option );
                }
                else if ( params._color.has_value() )
                {
                    inoutSlot._customization.setColor( params._name, *params._color );
                }
                else
                {
                    inoutSlot._customization.setNumber( params._name, *params._value );
                }
            }

            /** @brief `<Equip slot>` 의 `<Value>` 를 읽는 쪽입니다. 오류는 문맥에 남아 로드가 지므로 줄은 늘 true 다. */
            struct SlotReader
            {
                CharacterAppearanceSlotDef& _slot;
                const hashed_string&        _presetID;
                const XMLSourceText&        _source;

                bool readValue( const XMLNode& node, ValidationContext& context )
                {
                    readItemValue( node, _slot, context, _source, _presetID );
                    return true;
                }
            };

            /** @brief 프리셋 하나의 자식(`<Value>` · `<Equip>` · `<SkinLayer>` · `<SocketOverride>`)을 읽는 쪽입니다. 줄은 늘 true 다(위와 같은 까닭). */
            struct PresetReader
            {
                CharacterAppearanceDef& _def;
                const XMLSourceText&    _source;

                bool readValue( const XMLNode& node, ValidationContext& context )
                {
                    CharacterAppearanceCatalogInternal::readValue( node, _def, context, _source );
                    return true;
                }
                bool readEquip( const XMLNode& node, ValidationContext& context )
                {
                    CharacterAppearanceCatalogInternal::readEquip( node, _def, context, _source );
                    return true;
                }
                bool readSkinLayer( const XMLNode& node, ValidationContext& context )
                {
                    SkinLayerValue layer;
                    if ( layer.readFromXML( node, context, _source ) )
                        _def._listSkinLayer.push_back( layer );
                    return true;
                }
                bool readSocketOverride( const XMLNode& node, ValidationContext& context )
                {
                    const AppearanceSocketOverrideParams params = GameDataXML::readLeafDef<AppearanceSocketOverrideParams>( node, _source, context )._value;
                    const AppearanceSocketOverride       socketOverride{ params.makePlacement(), params._name };
                    if ( socketOverride._name.empty() || socketOverride._placement.isEmpty() )
                        context.addError( "Appearance.SocketOverrideInvalid", "%#: preset '%#' <SocketOverride> needs a name and a parent", _source._path, _def._id.c_str() );
                    else
                        _def._listSocketOverride.push_back( socketOverride );
                    return true;
                }
            };

            static void readEquip( const XMLNode& node, CharacterAppearanceDef& inoutDef, ValidationContext& context, const XMLSourceText& source )
            {
                const CharacterAppearanceEquipParams params = GameDataXML::readDef<CharacterAppearanceEquipParams>( node, source, context )._value; // 오류는 보고서에 쌓인다
                if ( params._set.empty() == false )
                {
                    if ( params._slot.has_value() )
                        context.addError( "Appearance.EquipmentSetAndSlot", "%#: preset '%#' <Equip> names both a set and a slot", source._path, inoutDef._id.c_str() );
                    inoutDef._listSet.push_back( params._set );
                    return;
                }
                CharacterAppearanceSlotDef slot;
                slot._slot          = params._slot.value_or( hashed_string{} ); // 세트가 없으면 필수 — 아래에서 확인한다
                slot._listItem      = params._listItem;
                slot._visibleVisual = params._visible;
                slot._state         = params._state;
                slot._damage        = params._damage;
                slot._bClear        = params._bClear ? SW_TRUE : SW_FALSE;
                if ( params._bClear && slot._listItem.empty() == false )
                    context.addError( "Appearance.EquipClearWithItem", "%#: preset '%#' <Equip slot='%#'> has both clear and item", source._path, inoutDef._id.c_str(), slot._slot.c_str() );
                using Element                          = XMLCatalogElement<SlotReader>;
                static constexpr Element kArrElement[] = {
                    Element::of<&SlotReader::readValue>( "Value" ),
                };
                SlotReader reader{ slot, inoutDef._id, source };
                XMLElementReadResult::readChildren( reader, node, context, kArrElement, source ).relayTo( context );
                if ( slot._slot.empty() )
                {
                    context.addError( "Appearance.EquipNeedsSetOrSlot", "%#: preset '%#' <Equip> needs a set or a slot", source._path, inoutDef._id.c_str() );
                    return;
                }
                (void)GameDataXML::addUnique<&CharacterAppearanceSlotDef::_slot>( slot, node, source, context, inoutDef._listSlot, inoutDef._id.c_str() ); // 두 번 채운 슬롯은 오류로 남는다
            }

            /** @brief 프리셋 하나를 읽습니다. 오류는 보고서에 쌓이고, id 가 빠졌으면 결과의 `_id` 가 비어 있습니다. */
            static CharacterAppearanceDef readPreset( const XMLNode& node, ValidationContext& context, const XMLSourceText& source )
            {
                CharacterAppearanceDef def = GameDataXML::readDef<CharacterAppearanceDef>( node, source, context )._value;
                if ( def._id.empty() )
                    return def;
                def._source                            = string( source._path );
                using Element                          = XMLCatalogElement<PresetReader>;
                static constexpr Element kArrElement[] = {
                    Element::of<&PresetReader::readValue>( "Value" ),
                    Element::of<&PresetReader::readEquip>( "Equip" ),
                    Element::of<&PresetReader::readSkinLayer>( "SkinLayer" ),
                    Element::of<&PresetReader::readSocketOverride>( "SocketOverride" ),
                };
                PresetReader reader{ def, source };
                XMLElementReadResult::readChildren( reader, node, context, kArrElement, source ).relayTo( context );
                return def;
            }

            /** @brief 카탈로그 파일의 `<CharacterAppearance>` 하나를 읽어 더합니다. 오류는 문맥에 남아 로드가 지므로 줄은 늘 true 다. */
            static bool readEntry( XMLCatalogEntryReader<CharacterAppearanceDef>& reader, const XMLNode& node, ValidationContext& context )
            {
                const CharacterAppearanceDef def = readPreset( node, context, reader._source );
                // 빠진 id 는 위 읽기가, 겹친 id 는 더하기가 보고서에 남긴다.
                if ( def._id.empty() == false )
                    (void)GameDataXML::addUnique<&CharacterAppearanceDef::_source>( def, node, reader._source, context, reader._catalog );
                return true;
            }

            // --- 쓰기 — 위 읽기와 같은 형식(이름 목록은 쉼표, 색은 공백으로 나눈 rgba, 색 목록은 ;) -----------------------------------------

            /** @brief 실수들을 공백으로 나눈 글입니다(읽기의 "x y z" · "r g b a" 꼴). */
            static string formatNumbers( std::initializer_list<float32> listValue )
            {
                string text;
                for ( const float32 value : listValue )
                {
                    if ( text.empty() == false )
                        text += ' ';
                    StringUtil::appendNumber( text, value );
                }
                return text;
            }

            static string formatColor( const float4& color ) { return formatNumbers( { color._x, color._y, color._z, color._w } ); }

            /** @brief 이름 목록 속성 — 비었으면 쓰지 않는다(읽기가 빈 목록을 "적지 않음" 으로 본다). */
            static void appendNameList( const XMLNode& node, const utf8* pAttribute, const vector<hashed_string>& listName )
            {
                if ( listName.empty() )
                    return;
                string text;
                StringUtil::appendJoined( text, listName, ",", []( const hashed_string& name )
                { return name.c_str(); } );
                node.setAttribute( pAttribute, string_view( text ) );
            }

            static void appendName( const XMLNode& node, const utf8* pAttribute, const hashed_string& name )
            {
                if ( name.empty() == false )
                    node.setAttribute( pAttribute, name.c_str() );
            }

            static void writeValue( const XMLNode& parent, const CharacterAppearanceValueDef& value )
            {
                const XMLNode node = parent.appendChild( "Value" );
                node.setAttribute( "name", value._parameter.c_str() );
                if ( value._bHasNumber == SW_TRUE && value._min == value._max )
                {
                    node.setAttribute( "value", value._min );
                }
                else if ( value._bHasNumber == SW_TRUE )
                {
                    node.setAttribute( "min", value._min );
                    node.setAttribute( "max", value._max );
                }
                else if ( value._listOption.empty() == false )
                {
                    appendNameList( node, "option", value._listOption );
                }
                else
                {
                    string colors;
                    StringUtil::appendJoined( colors, value._listColor, "; ", &formatColor );
                    node.setAttribute( "color", string_view( colors ) );
                }
            }

            static void writeSlot( const XMLNode& parent, const CharacterAppearanceSlotDef& slot )
            {
                const XMLNode node = parent.appendChild( "Equip" );
                node.setAttribute( "slot", slot._slot.c_str() );
                if ( slot._bClear == SW_TRUE )
                    node.setAttribute( "clear", "true" );
                else
                    appendNameList( node, "item", slot._listItem );
                appendName( node, "visible", slot._visibleVisual );
                appendName( node, "state", slot._state );
                if ( slot._damage != 0.0f )
                    node.setAttribute( "damage", slot._damage );
            }

            static void writeSocketOverride( const XMLNode& parent, const AppearanceSocketOverride& socketOverride )
            {
                const XMLNode node = parent.appendChild( "SocketOverride" );
                node.setAttribute( "name", socketOverride._name.c_str() );
                appendNameList( node, "parent", socketOverride._placement._listSocket );
                const float3& offset = socketOverride._placement._offset;
                if ( offset != float3::Zero )
                    node.setAttribute( "offset", string_view( formatNumbers( { offset._x, offset._y, offset._z } ) ) );
                if ( socketOverride._placement._rotation != EulerAngles{} )
                {
                    const PackedFloats degrees = PackedValueTraits<EulerAngles>::toFloats( socketOverride._placement._rotation ); // 다시 읽으면 같은 각인 가장 짧은 도
                    node.setAttribute( "rotation", string_view( formatNumbers( { degrees._arrValue[0], degrees._arrValue[1], degrees._arrValue[2] } ) ) );
                }
            }

            template <typename TList>
            static void replaceIfGiven( TList& inoutList, const TList& listGiven )
            {
                if ( listGiven.empty() == false )
                    inoutList = listGiven;
            }

            static hashed_string pickName( const vector<hashed_string>& listCandidate, uint32 seed, uint64 key )
            {
                if ( listCandidate.empty() )
                    return hashed_string{};
                return listCandidate[CharacterAppearanceCatalog::pickIndex( seed, key, static_cast<uint32>( listCandidate.size() ) )];
            }

            /** @brief 프리셋의 꾸미기 값 범위에서 시드로 값을 골라 @p inoutSpec 에 넣습니다. 스키마에 없는 매개변수는 건너뜁니다. */
            static void pickCustomization( const CharacterAppearanceDef& merged, const CustomizationSchemaCatalog& schemas, uint32 seed, ExpandedAppearance& inoutSpec )
            {
                const CustomizationSchemaDef* pSchema = schemas.findSchema( merged._schema );
                for ( const CharacterAppearanceValueDef& value : merged._listValue )
                {
                    const CustomizationParamDef* pParam = pSchema != nullptr ? pSchema->findParameter( value._parameter ) : nullptr;
                    if ( pParam == nullptr )
                        continue;
                    const uint64 key = value._parameter.getHash();
                    switch ( pParam->_type )
                    {
                        case CustomizationType::Slider:
                        {
                            inoutSpec._customization.setNumber( value._parameter, value._min + ( value._max - value._min ) * CharacterAppearanceCatalog::pickUnit( seed, key ) );
                            break;
                        }
                        case CustomizationType::Color:
                        {
                            if ( value._listColor.empty() == false )
                            {
                                inoutSpec._customization.setColor( value._parameter,
                                                                   value._listColor[CharacterAppearanceCatalog::pickIndex( seed, key, static_cast<uint32>( value._listColor.size() ) )] );
                            }
                            break;
                        }
                        case CustomizationType::Choice:
                        case CustomizationType::Attachment:
                        {
                            if ( value._listOption.empty() == false )
                                inoutSpec._customization.setOption( value._parameter, pickName( value._listOption, seed, key ) );
                            break;
                        }
                    }
                }
            }

            /**
             * @brief 프리셋 체인의 레이어 하나의 장비 구성을 적용합니다. 세트를 먼저, 그다음 슬롯을 적용합니다.
             * @details 다른 아이템으로 바뀐 슬롯은 요청을 비우고 다시 채운다. 같은 아이템이면 앞 레이어의 상태와 꾸미기를 남긴다.
             */
            static void applySlotLayer( const CharacterAppearanceDef& level, const EquipmentSetCatalog& sets, uint32 seed, vector<EquipmentSetPieceDef>& inoutListPiece,
                                        ExpandedAppearance& inoutSpec )
            {
                for ( const hashed_string& setID : level._listSet )
                {
                    const EquipmentSetDef* pSet = sets.findSet( setID );
                    if ( pSet == nullptr )
                        continue;
                    sets.computePieces( *pSet, inoutSpec._bodyType, inoutListPiece );
                    for ( const EquipmentSetPieceDef& piece : inoutListPiece )
                    {
                        AppearanceSlotRequest* pRequest = inoutSpec.findSlot( piece._slot );
                        if ( pRequest == nullptr )
                            continue;
                        *pRequest         = AppearanceSlotRequest{};
                        pRequest->_slot   = piece._slot;
                        pRequest->_itemID = piece._listItem.front();
                    }
                }
                for ( const CharacterAppearanceSlotDef& slot : level._listSlot )
                {
                    AppearanceSlotRequest* pRequest = inoutSpec.findSlot( slot._slot );
                    if ( pRequest == nullptr )
                        continue;
                    if ( slot._bClear == SW_TRUE )
                    {
                        *pRequest       = AppearanceSlotRequest{};
                        pRequest->_slot = slot._slot;
                        continue;
                    }
                    if ( slot._listItem.empty() == false )
                    {
                        const hashed_string itemID = pickName( slot._listItem, seed, slot._slot.getHash() ^ kKeySlot );
                        if ( itemID != pRequest->_itemID )
                        {
                            *pRequest       = AppearanceSlotRequest{};
                            pRequest->_slot = slot._slot;
                        }
                        pRequest->_itemID = itemID;
                    }
                    if ( slot._visibleVisual.empty() == false )
                        pRequest->_visibleVisual = slot._visibleVisual;
                    if ( slot._state.empty() == false )
                        pRequest->_state = slot._state;
                    if ( slot._damage > 0.0f )
                        pRequest->_damage = slot._damage;
                    pRequest->_customization.overlay( slot._customization );
                }
            }
        };
    } // namespace

    AppearanceSlotRequest* ExpandedAppearance::findSlot( const hashed_string& slot )
    {
        return VectorUtil::findBy<&AppearanceSlotRequest::_slot>( _listSlot, slot );
    }

    const AppearanceSlotRequest* ExpandedAppearance::findSlot( const hashed_string& slot ) const
    {
        return VectorUtil::findBy<&AppearanceSlotRequest::_slot>( _listSlot, slot );
    }

    void ExpandedAppearance::applyEquipment( const Equipment& equipment )
    {
        const ItemCatalog& catalog = equipment.getCatalog();
        for ( AppearanceSlotRequest& request : _listSlot )
        {
            const EquipmentSlot* pEquipSlot = VectorUtil::findBy<&EquipmentSlot::_name>( equipment.getSlots(), request._slot );
            const bool           bEmpty     = pEquipSlot == nullptr || pEquipSlot->_item.isEmpty();
            request._itemID                 = bEmpty ? hashed_string{} : pEquipSlot->_item._itemID;
            if ( bEmpty )
            {
                request._customization.clear();
                request._listDetachedPart.clear();
                request._damage      = 0.0f;
                request._bSuppressed = SW_FALSE;
                continue;
            }
            const InventorySlot& item = pEquipSlot->_item;
            const ItemDef*       pDef = catalog.find( item._itemID );
            const float32        worn = pDef != nullptr && pDef->_maxDurability > 0.0f ? 1.0f - MathUtil::saturate( item._durability / pDef->_maxDurability ) : 0.0f;
            request._customization    = item.getCustomization();
            request._listDetachedPart = item._listDetachedPart;
            request._damage           = ResolvedAppearance::snapDamage( MathUtil::max( item._damage, worn ) );
            request._bSuppressed      = pEquipSlot->_bSuppressed;
        }
    }

    bool CharacterAppearanceCatalog::load( const XMLNode& root, ValidationContext& context, const XMLSourceText& source )
    {
        clear();
        const size_t errorCountBefore = context.getIssues().size();
        GameDataXML::reportRootAttributes( root, source, context );
        (void)XMLCatalogEntryReader<CharacterAppearanceDef>::readRoot<&CharacterAppearanceCatalogInternal::readEntry>( _presetCatalog, root, "CharacterAppearance", context, source );
        return context.getIssues().size() == errorCountBefore;
    }

    bool CharacterAppearanceCatalog::loadPresetFromNode( const XMLNode& presetNode, ValidationContext& context, const XMLSourceText& source )
    {
        const size_t errorCountBefore = context.getIssues().size();
        if ( presetNode.isNamed( "CharacterAppearance" ) == false )
        {
            context.addError( "Appearance.RootUnknown", "%#: a preset asset needs a <CharacterAppearance> root, got <%#>", source._path, presetNode.getName() );
            return false;
        }
        const CharacterAppearanceDef def = CharacterAppearanceCatalogInternal::readPreset( presetNode, context, source ); // 빠진 id 도 보고서에 남는다
        if ( context.getIssues().size() != errorCountBefore )
            return false;
        // 같은 출처를 다시 읽으면(다시 내보낸 파일) 바꾸고, 다른 출처의 같은 id 는 load 처럼 겹침 오류로 거절해 먼저 것을 둔다.
        const CharacterAppearanceDef* pExisting = _presetCatalog.find( def._id );
        if ( pExisting != nullptr && pExisting->_source == def._source )
            return _presetCatalog.replace( def );
        return GameDataXML::addUnique<&CharacterAppearanceDef::_source>( def, presetNode, source, context, _presetCatalog );
    }

    expected<void> CharacterAppearanceCatalog::writePresetToNode( const CharacterAppearanceDef& def, const XMLNode& outNode )
    {
        using Internal = CharacterAppearanceCatalogInternal;
        if ( def._id.empty() )
            return unexpected( Error{ ErrorType::InvalidArgument, "a preset needs an id" } );
        for ( const CharacterAppearanceSlotDef& slot : def._listSlot )
        {
            if ( slot._customization.isEmpty() == false )
                return unexpected( Error{ ErrorType::Unsupported, "the slot has item instance values, which a preset asset cannot carry yet", slot._slot.c_str() } );
        }
        outNode.setAttribute( "id", def._id.c_str() );
        Internal::appendName( outNode, "parent", def._parent );
        Internal::appendName( outNode, "schema", def._schema );
        Internal::appendName( outNode, "bodyProfile", def._bodyProfile );
        Internal::appendNameList( outNode, "bodyType", def._listBodyType );
        Internal::appendNameList( outNode, "bodyShape", def._listBodyShape );
        Internal::appendNameList( outNode, "face", def._listFace );
        Internal::appendNameList( outNode, "body", def._listBody );
        string tags;
        for ( const TagID& tag : def._tags.getTags() )
        {
            if ( tags.empty() == false )
                tags += ',';
            tags += tag.getString();
        }
        if ( tags.empty() == false )
            outNode.setAttribute( "tags", string_view( tags ) );
        for ( const CharacterAppearanceValueDef& value : def._listValue )
        {
            Internal::writeValue( outNode, value );
        }
        for ( const hashed_string& setID : def._listSet )
        {
            outNode.appendChild( "Equip" ).setAttribute( "set", setID.c_str() );
        }
        for ( const CharacterAppearanceSlotDef& slot : def._listSlot )
        {
            Internal::writeSlot( outNode, slot );
        }
        for ( const AppearanceSocketOverride& socketOverride : def._listSocketOverride )
        {
            Internal::writeSocketOverride( outNode, socketOverride );
        }
        for ( const SkinLayerValue& layer : def._listSkinLayer )
        {
            layer.writeToXML( outNode.appendChild( "SkinLayer" ) );
        }
        return {};
    }

    bool CharacterAppearanceCatalog::collectChain( const hashed_string& id, vector<const CharacterAppearanceDef*>& outListChain ) const
    {
        outListChain.clear();
        for ( const CharacterAppearanceDef* pDef = findPreset( id ); pDef != nullptr; pDef = pDef->_parent.empty() ? nullptr : findPreset( pDef->_parent ) )
        {
            if ( VectorUtil::addUnique( outListChain, pDef ) == false )
                return false; // 순환
            if ( pDef->_parent.empty() == false && findPreset( pDef->_parent ) == nullptr )
                return false; // 알 수 없는 부모
        }
        // 루트에서 잎 방향으로 처리한다.
        VectorUtil::reverse( outListChain );
        return outListChain.empty() == false;
    }

    bool CharacterAppearanceCatalog::mergeChain( const hashed_string& id, CharacterAppearanceDef& outMerged, vector<const CharacterAppearanceDef*>& outListChain ) const
    {
        if ( collectChain( id, outListChain ) == false )
            return false;
        outMerged     = CharacterAppearanceDef{};
        outMerged._id = id;
        for ( const CharacterAppearanceDef* pLevel : outListChain )
        {
            const CharacterAppearanceDef& level = *pLevel;
            if ( level._schema.empty() == false )
                outMerged._schema = level._schema;
            if ( level._bodyProfile.empty() == false )
                outMerged._bodyProfile = level._bodyProfile;
            CharacterAppearanceCatalogInternal::replaceIfGiven( outMerged._listSkinLayer, level._listSkinLayer );
            CharacterAppearanceCatalogInternal::replaceIfGiven( outMerged._listBodyType, level._listBodyType );
            CharacterAppearanceCatalogInternal::replaceIfGiven( outMerged._listBodyShape, level._listBodyShape );
            CharacterAppearanceCatalogInternal::replaceIfGiven( outMerged._listFace, level._listFace );
            CharacterAppearanceCatalogInternal::replaceIfGiven( outMerged._listBody, level._listBody );
            for ( const TagID tag : level._tags.getTags() )
            {
                outMerged._tags.addTag( tag );
            }
            outMerged._listSet.insert( outMerged._listSet.end(), level._listSet.begin(), level._listSet.end() );
            for ( const CharacterAppearanceValueDef& value : level._listValue )
            {
                VectorUtil::upsertBy<&CharacterAppearanceValueDef::_parameter>( outMerged._listValue, value );
            }
            for ( const CharacterAppearanceSlotDef& slot : level._listSlot )
            {
                VectorUtil::upsertBy<&CharacterAppearanceSlotDef::_slot>( outMerged._listSlot, slot );
            }
            for ( const AppearanceSocketOverride& socketOverride : level._listSocketOverride )
            {
                VectorUtil::upsertBy<&AppearanceSocketOverride::_name>( outMerged._listSocketOverride, socketOverride );
            }
        }
        return true;
    }

    uint32 CharacterAppearanceCatalog::pickIndex( uint32 seed, uint64 keyHash, uint32 count )
    {
        if ( count <= 1 )
            return 0;
        const uint32 key = CharacterAppearanceCatalogInternal::foldKey( keyHash );
        return RandomMix::mix32( seed ^ RandomMix::mix32( key ) ) % count;
    }

    float32 CharacterAppearanceCatalog::pickUnit( uint32 seed, uint64 keyHash )
    {
        const uint32 key = CharacterAppearanceCatalogInternal::foldKey( keyHash );
        return RandomMix::toUnitFloat( RandomMix::mix32( seed ^ RandomMix::mix32( key ^ CharacterAppearanceCatalogInternal::kVariationSalt ) ) );
    }

    bool CharacterAppearanceCatalog::expand( const hashed_string& id, uint32 seed, const SlotCatalog& slotTable, const EquipmentSetCatalog& sets, const CustomizationSchemaCatalog& schemas,
                                             ExpandedAppearance& outSpec ) const
    {
        CharacterAppearanceDef                merged;
        vector<const CharacterAppearanceDef*> listChain;
        if ( mergeChain( id, merged, listChain ) == false )
            return false;
        using Internal              = CharacterAppearanceCatalogInternal;
        outSpec                     = ExpandedAppearance{};
        outSpec._presetID           = id;
        outSpec._seed               = seed;
        outSpec._schema             = merged._schema;
        outSpec._bodyProfile        = merged._bodyProfile;
        outSpec._tags               = merged._tags;
        outSpec._bodyType           = Internal::pickName( merged._listBodyType, seed, Internal::kKeyBodyType );
        outSpec._bodyShape          = Internal::pickName( merged._listBodyShape, seed, Internal::kKeyBodyShape );
        outSpec._face               = Internal::pickName( merged._listFace, seed, Internal::kKeyFace );
        outSpec._bodyVisual         = Internal::pickName( merged._listBody, seed, Internal::kKeyBody );
        outSpec._listSocketOverride = merged._listSocketOverride;
        outSpec._listSkinLayer      = merged._listSkinLayer;
        Internal::pickCustomization( merged, schemas, seed, outSpec );

        for ( const AppearanceSlotDef& slotDef : slotTable.getSlots() )
        {
            AppearanceSlotRequest request;
            request._slot = slotDef._name;
            outSpec._listSlot.push_back( request );
        }
        // 장비 구성은 레이어마다 세트, 슬롯 순서로 적용한다. 아래 레이어의 세트가 위 레이어의 슬롯을 덮어쓴다.
        vector<EquipmentSetPieceDef> listPiece;
        for ( const CharacterAppearanceDef* pLevel : listChain )
        {
            Internal::applySlotLayer( *pLevel, sets, seed, listPiece, outSpec );
        }
        return true;
    }
} // namespace sw

#include "CharacterAppearanceCatalog.cpp.gen.inl"
