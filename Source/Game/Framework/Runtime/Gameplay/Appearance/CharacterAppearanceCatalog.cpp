#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/String/StringUtil.h"

#include "Engine/Reflection/InstancedStruct.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogReadResult.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceXMLUtil.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CustomizationSchemaDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/EquipmentSetCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ResolvedAppearance.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/SlotCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"

namespace sw
{
    namespace
    {
        struct CharacterAppearanceInternal
        {
            static constexpr const utf8* kArrValueAttribute[]     = { "name", "value", "min", "max", "color", "colors", "option", "options" };
            static constexpr const utf8* kArrItemValueAttribute[] = { "name", "value", "color", "option" };
            static constexpr const utf8* kArrEquipAttribute[]     = { "set", "slot", "item", "items", "visible", "state", "damage" };
            static constexpr const utf8* kArrSocketAttribute[]    = { "name", "parent", "offset", "rotation" };

            // 뽑기 키: 슬롯이나 매개변수 이름 해시와 섞어서 키마다 다른 난수열을 쓴다.
            static constexpr uint64 kKeyBodyType  = 0x51ed2701a3c1b5e7ull;
            static constexpr uint64 kKeyBodyShape = 0x8b1f0e3d77c2a941ull;
            static constexpr uint64 kKeyFace      = 0x2c64f3a9d05be813ull;
            static constexpr uint64 kKeyBody      = 0xe7a90c4b6612f3d5ull;
            static constexpr uint64 kKeySlot      = 0x9d3b5c7e1f2a4068ull;

            /** @brief ";" 로 나뉜 "r g b a" 색 목록을 읽습니다. 정확히 네 실수가 아닌 색은 @p context 에 오류를 더하고 목록에 넣지 않습니다. */
            static void readColors( string_view text, vector<float4>& outListColor, ValidationContext& context, string_view sourceName )
            {
                for ( const string_view token : InstancedStructText::splitList( text, ';' ) )
                {
                    float4 color{};
                    if ( XMLReadUtil::parseFloat4( token, color ) )
                        outListColor.push_back( color );
                    else
                        context.addError( "Appearance.ColorShape", "%#: color '%#' must be four numbers \"r g b a\"", sourceName, token );
                }
            }

            static void readValue( const XMLNode& node, CharacterAppearanceDef& inoutDef, ValidationContext& context, string_view sourceName )
            {
                (void)AppearanceXMLUtil::reportUnknownAttributes( node, kArrValueAttribute, context, sourceName );
                CharacterAppearanceValueDef value;
                AppearanceXMLUtil::readAttribute( node, "name", Requirement::Required, value._parameter, context, sourceName );
                AppearanceXMLUtil::readNameList( node, "option", value._listOption, context );
                AppearanceXMLUtil::readNameList( node, "options", value._listOption, context );
                readColors( node.getAttributeText( "color" ), value._listColor, context, sourceName );
                readColors( node.getAttributeText( "colors" ), value._listColor, context, sourceName );
                const bool bFixed = node.findAttribute( "value" ) != nullptr;
                const bool bRange = node.findAttribute( "min" ) != nullptr && node.findAttribute( "max" ) != nullptr;
                value._bHasNumber = bFixed || bRange ? SW_TRUE : SW_FALSE;
                // 고정값이면 min = max = value 이다. 어느 모양도 아니면 아래의 모양 검사가 오류로 남긴다.
                constexpr float32 kAnyFloat = MathUtil::kMaxFloat;
                if ( bFixed )
                {
                    AppearanceXMLUtil::readAttributeInRange( node, "value", Requirement::Optional, -kAnyFloat, kAnyFloat, value._min, context, sourceName );
                    value._max = value._min;
                }
                else if ( bRange )
                {
                    AppearanceXMLUtil::readAttributeInRange( node, "min", Requirement::Optional, -kAnyFloat, kAnyFloat, value._min, context, sourceName );
                    AppearanceXMLUtil::readAttributeInRange( node, "max", Requirement::Optional, -kAnyFloat, kAnyFloat, value._max, context, sourceName );
                }
                const int32 shapeCount         = ( value._bHasNumber == SW_TRUE ? 1 : 0 ) + ( value._listOption.empty() ? 0 : 1 ) + ( value._listColor.empty() ? 0 : 1 );
                const bool  bInvalidValueShape = value._parameter.empty() || shapeCount != 1 || value._max < value._min;
                if ( bInvalidValueShape )
                {
                    context.addError( "Appearance.PresetValueShape", "%#: preset '%#' <Value name='%#'> needs exactly one of value / min+max / option(s) / color(s)", sourceName, inoutDef._id.c_str(), value._parameter.c_str() );
                    return;
                }
                for ( CharacterAppearanceValueDef& existing : inoutDef._listValue )
                {
                    if ( existing._parameter == value._parameter )
                    {
                        context.addError( "Appearance.PresetValueRepeated", "%#: preset '%#' sets '%#' twice", sourceName, inoutDef._id.c_str(), value._parameter.c_str() );
                        return;
                    }
                }
                inoutDef._listValue.push_back( value );
            }

            static void readItemValue( const XMLNode& node, CharacterAppearanceSlotDef& inoutSlot, ValidationContext& context, string_view sourceName, const hashed_string& presetID )
            {
                (void)AppearanceXMLUtil::reportUnknownAttributes( node, kArrItemValueAttribute, context, sourceName );
                hashed_string parameter;
                AppearanceXMLUtil::readAttribute( node, "name", Requirement::Required, parameter, context, sourceName );
                if ( node.findAttribute( "option" ) != nullptr )
                {
                    hashed_string option;
                    AppearanceXMLUtil::readAttribute( node, "option", Requirement::Required, option, context, sourceName );
                    inoutSlot._customization.setOption( parameter, option );
                }
                else if ( node.findAttribute( "color" ) != nullptr )
                {
                    float4 color{};
                    AppearanceXMLUtil::readAttribute( node, "color", Requirement::Required, color, context, sourceName );
                    inoutSlot._customization.setColor( parameter, color );
                }
                else if ( node.findAttribute( "value" ) != nullptr )
                {
                    float32 number = 0.0f;
                    if ( XMLReadUtil::readAttribute( node, "value", Requirement::Required, context, number ) )
                        inoutSlot._customization.setNumber( parameter, number );
                    else
                        context.addError( "Appearance.ValueInvalid", "%#: preset '%#' slot '%#' item value '%#' has an invalid value", sourceName, presetID.c_str(), inoutSlot._slot.c_str(), parameter.c_str() );
                }
                else
                {
                    context.addError( "Appearance.PresetItemValueShape", "%#: preset '%#' slot '%#' item value '%#' needs value / color / option", sourceName, presetID.c_str(), inoutSlot._slot.c_str(), parameter.c_str() );
                }
            }

            /** @brief `<Equip slot>` 의 `<Value>` 를 읽는 쪽입니다. 오류는 문맥에 남아 로드가 지므로 줄은 늘 true 다. */
            struct SlotReader
            {
                CharacterAppearanceSlotDef& _slot;
                const hashed_string&        _presetID;
                string_view                 _sourceName;

                bool readValue( const XMLNode& node, ValidationContext& context )
                {
                    readItemValue( node, _slot, context, _sourceName, _presetID );
                    return true;
                }
            };

            /** @brief 프리셋 하나의 자식(`<Value>` · `<Equip>` · `<SkinLayer>` · `<SocketOverride>`)을 읽는 쪽입니다. 줄은 늘 true 다(위와 같은 까닭). */
            struct PresetReader
            {
                CharacterAppearanceDef& _def;
                string_view             _sourceName;

                bool readValue( const XMLNode& node, ValidationContext& context )
                {
                    CharacterAppearanceInternal::readValue( node, _def, context, _sourceName );
                    return true;
                }
                bool readEquip( const XMLNode& node, ValidationContext& context )
                {
                    CharacterAppearanceInternal::readEquip( node, _def, context, _sourceName );
                    return true;
                }
                bool readSkinLayer( const XMLNode& node, ValidationContext& context )
                {
                    SkinLayerValue layer;
                    if ( layer.readFromXML( node, context, _sourceName ) )
                        _def._listSkinLayer.push_back( layer );
                    return true;
                }
                bool readSocketOverride( const XMLNode& node, ValidationContext& context )
                {
                    (void)AppearanceXMLUtil::reportUnknownAttributes( node, kArrSocketAttribute, context, _sourceName );
                    AppearanceSocketOverride socketOverride;
                    AppearanceXMLUtil::readAttribute( node, "name", Requirement::Required, socketOverride._name, context, _sourceName );
                    AppearanceXMLUtil::readPlacement( node, "parent", socketOverride._placement, context, _sourceName );
                    if ( socketOverride._name.empty() || socketOverride._placement.isEmpty() )
                        context.addError( "Appearance.SocketOverrideInvalid", "%#: preset '%#' <SocketOverride> needs a name and a parent", _sourceName, _def._id.c_str() );
                    else
                        _def._listSocketOverride.push_back( socketOverride );
                    return true;
                }
            };

            static void readEquip( const XMLNode& node, CharacterAppearanceDef& inoutDef, ValidationContext& context, string_view sourceName )
            {
                (void)AppearanceXMLUtil::reportUnknownAttributes( node, kArrEquipAttribute, context, sourceName );
                hashed_string setID;
                (void)XMLReadUtil::readAttribute( node, "set", Requirement::Optional, context, setID ); // 세트 또는 슬롯 중 하나라 아래에서 확인한다(오류는 문맥에 남는다)
                if ( setID.empty() == false )
                {
                    if ( node.findAttribute( "slot" ) != nullptr )
                        context.addError( "Appearance.EquipmentSetAndSlot", "%#: preset '%#' <Equip> names both a set and a slot", sourceName, inoutDef._id.c_str() );
                    inoutDef._listSet.push_back( setID );
                    return;
                }
                CharacterAppearanceSlotDef slot;
                (void)XMLReadUtil::readAttribute( node, "slot", Requirement::Optional, context, slot._slot ); // 세트가 없으면 필수 — 아래에서 확인한다
                AppearanceXMLUtil::readNameList( node, "item", slot._listItem, context );
                AppearanceXMLUtil::readNameList( node, "items", slot._listItem, context );
                slot._bClear = node.findAttribute( "item" ) != nullptr && slot._listItem.empty() ? SW_TRUE : SW_FALSE;
                (void)XMLReadUtil::readAttribute( node, "visible", Requirement::Optional, context, slot._visibleVisual );
                (void)XMLReadUtil::readAttribute( node, "state", Requirement::Optional, context, slot._state );
                AppearanceXMLUtil::readAttributeInRange( node, "damage", Requirement::Optional, 0.0f, 1.0f, slot._damage, context, sourceName );
                using Element                          = XMLCatalogElement<SlotReader>;
                static constexpr Element kArrElement[] = {
                    Element::of<&SlotReader::readValue>( "Value" ),
                };
                SlotReader reader{ slot, inoutDef._id, sourceName };
                (void)XMLCatalogReadResult::readChildren( reader, node, context, kArrElement, XMLSourceText{ sourceName, {} } );
                if ( slot._slot.empty() )
                {
                    context.addError( "Appearance.EquipNeedsSetOrSlot", "%#: preset '%#' <Equip> needs a set or a slot", sourceName, inoutDef._id.c_str() );
                    return;
                }
                for ( const CharacterAppearanceSlotDef& existing : inoutDef._listSlot )
                {
                    if ( existing._slot == slot._slot )
                    {
                        context.addError( "Appearance.EquipmentSlotRepeated", "%#: preset '%#' equips slot '%#' twice", sourceName, inoutDef._id.c_str(), slot._slot.c_str() );
                        return;
                    }
                }
                inoutDef._listSlot.push_back( slot );
            }

            static void readPreset( const XMLNode& node, CharacterAppearanceDef& outDef, ValidationContext& context, string_view sourceName )
            {
                // 부르는 쪽이 칸 밖 값(id · 출처)만 넣은 새 값이라 덮어쓰기로 읽는다. 오류는 보고서에 쌓인다.
                (void)AppearanceXMLUtil::overlayProperties( node, outDef, context, sourceName, { "id", "tags" } );
                AppearanceXMLUtil::readTags( node, "tags", outDef._tags, context, sourceName );
                using Element                          = XMLCatalogElement<PresetReader>;
                static constexpr Element kArrElement[] = {
                    Element::of<&PresetReader::readValue>( "Value" ),
                    Element::of<&PresetReader::readEquip>( "Equip" ),
                    Element::of<&PresetReader::readSkinLayer>( "SkinLayer" ),
                    Element::of<&PresetReader::readSocketOverride>( "SocketOverride" ),
                };
                PresetReader reader{ outDef, sourceName };
                (void)XMLCatalogReadResult::readChildren( reader, node, context, kArrElement, XMLSourceText{ sourceName, {} } );
            }

            // --- 쓰기 — 위 읽기와 같은 형식(이름 목록은 쉼표, 색은 공백으로 나눈 rgba, 색 목록은 ;) -----------------------------------------

            static void appendNumber( string& inoutText, float32 value )
            {
                utf8         arrBuffer[constant::buffer::kMax64];
                const uint32 length = StringUtil::formatNumber( arrBuffer, static_cast<uint32>( sizeof( arrBuffer ) ), value );
                inoutText.append( arrBuffer, length );
            }

            static string formatColor( const float4& color )
            {
                string text;
                appendNumber( text, color._x );
                text += ' ';
                appendNumber( text, color._y );
                text += ' ';
                appendNumber( text, color._z );
                text += ' ';
                appendNumber( text, color._w );
                return text;
            }

            static string joinNames( const vector<hashed_string>& listName )
            {
                string text;
                for ( const hashed_string& name : listName )
                {
                    if ( text.empty() == false )
                        text += ',';
                    text += name.c_str();
                }
                return text;
            }

            /** @brief 이름 목록 속성 — 비었으면 쓰지 않는다(읽기가 빈 목록을 "적지 않음" 으로 본다). */
            static void appendNameList( const XMLNode& node, const utf8* pAttribute, const vector<hashed_string>& listName )
            {
                if ( listName.empty() == false )
                    node.appendAttribute( pAttribute, string_view( joinNames( listName ) ) );
            }

            static void appendName( const XMLNode& node, const utf8* pAttribute, const hashed_string& name )
            {
                if ( name.empty() == false )
                    node.appendAttribute( pAttribute, name.c_str() );
            }

            static void writeValue( const XMLNode& parent, const CharacterAppearanceValueDef& value )
            {
                const XMLNode node = parent.appendChild( "Value" );
                node.appendAttribute( "name", value._parameter.c_str() );
                if ( value._bHasNumber == SW_TRUE && value._min == value._max )
                {
                    node.appendAttribute( "value", value._min );
                }
                else if ( value._bHasNumber == SW_TRUE )
                {
                    node.appendAttribute( "min", value._min );
                    node.appendAttribute( "max", value._max );
                }
                else if ( value._listOption.size() == 1 )
                {
                    node.appendAttribute( "option", value._listOption[0].c_str() );
                }
                else if ( value._listOption.empty() == false )
                {
                    node.appendAttribute( "options", string_view( joinNames( value._listOption ) ) );
                }
                else
                {
                    string colors;
                    for ( const float4& color : value._listColor )
                    {
                        if ( colors.empty() == false )
                            colors += "; ";
                        colors += formatColor( color );
                    }
                    node.appendAttribute( value._listColor.size() == 1 ? "color" : "colors", string_view( colors ) );
                }
            }

            static void writeSlot( const XMLNode& parent, const CharacterAppearanceSlotDef& slot )
            {
                const XMLNode node = parent.appendChild( "Equip" );
                node.appendAttribute( "slot", slot._slot.c_str() );
                if ( slot._bClear == SW_TRUE )
                    node.appendAttribute( "item", "" );
                else if ( slot._listItem.size() == 1 )
                    node.appendAttribute( "item", slot._listItem[0].c_str() );
                else
                    appendNameList( node, "items", slot._listItem );
                appendName( node, "visible", slot._visibleVisual );
                appendName( node, "state", slot._state );
                if ( slot._damage != 0.0f )
                    node.appendAttribute( "damage", slot._damage );
            }

            static void writeSocketOverride( const XMLNode& parent, const AppearanceSocketOverride& socketOverride )
            {
                const XMLNode node = parent.appendChild( "SocketOverride" );
                node.appendAttribute( "name", socketOverride._name.c_str() );
                appendNameList( node, "parent", socketOverride._placement._listSocket );
                const float3& offset = socketOverride._placement._offset;
                string        text;
                if ( offset != float3::Zero )
                {
                    appendNumber( text, offset._x );
                    text += ' ';
                    appendNumber( text, offset._y );
                    text += ' ';
                    appendNumber( text, offset._z );
                    node.appendAttribute( "offset", string_view( text ) );
                }
                if ( socketOverride._placement._rotation != EulerAngles{} )
                {
                    const PackedFloats degrees = PackedValueTraits<EulerAngles>::toFloats( socketOverride._placement._rotation ); // 다시 읽으면 같은 각인 가장 짧은 도
                    text.clear();
                    appendNumber( text, degrees._arrValue[0] );
                    text += ' ';
                    appendNumber( text, degrees._arrValue[1] );
                    text += ' ';
                    appendNumber( text, degrees._arrValue[2] );
                    node.appendAttribute( "rotation", string_view( text ) );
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
            static void pickCustomization( const CharacterAppearanceDef& merged, const CustomizationSchemaCatalog& schemas, uint32 seed, CharacterAppearanceSpec& inoutSpec )
            {
                const CustomizationSchemaDef* pSchema = schemas.findSchema( merged._schema );
                for ( const CharacterAppearanceValueDef& value : merged._listValue )
                {
                    const CustomizationParamDef* pParam = pSchema != nullptr ? pSchema->findParameter( value._parameter ) : nullptr;
                    if ( pParam == nullptr )
                        continue;
                    const uint64 key = value._parameter.getHash();
                    switch ( pParam->_kind )
                    {
                        case CustomizationKind::Slider:
                        {
                            inoutSpec._customization.setNumber( value._parameter, value._min + ( value._max - value._min ) * CharacterAppearanceCatalog::pickUnit( seed, key ) );
                            break;
                        }
                        case CustomizationKind::Color:
                        {
                            if ( value._listColor.empty() == false )
                            {
                                inoutSpec._customization.setColor( value._parameter,
                                                                   value._listColor[CharacterAppearanceCatalog::pickIndex( seed, key, static_cast<uint32>( value._listColor.size() ) )] );
                            }
                            break;
                        }
                        case CustomizationKind::Choice:
                        case CustomizationKind::Attachment:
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
                                        CharacterAppearanceSpec& inoutSpec )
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
} // namespace sw

namespace sw
{
    AppearanceSlotRequest* CharacterAppearanceSpec::findSlot( const hashed_string& slot )
    {
        return VectorUtil::findBy<&AppearanceSlotRequest::_slot>( _listSlot, slot );
    }

    const AppearanceSlotRequest* CharacterAppearanceSpec::findSlot( const hashed_string& slot ) const
    {
        return VectorUtil::findBy<&AppearanceSlotRequest::_slot>( _listSlot, slot );
    }

    void CharacterAppearanceSpec::applyEquipment( const Equipment& equipment )
    {
        const ItemCatalog* pCatalog = equipment.getCatalog();
        for ( AppearanceSlotRequest& request : _listSlot )
        {
            const EquipmentSlot* pEquipSlot = nullptr;
            for ( const EquipmentSlot& equipSlot : equipment.getSlots() )
            {
                if ( equipSlot._name == request._slot )
                    pEquipSlot = &equipSlot;
            }
            const bool bEmpty = pEquipSlot == nullptr || pEquipSlot->_item.isEmpty();
            request._itemID   = bEmpty ? hashed_string{} : pEquipSlot->_item._itemID;
            if ( bEmpty )
            {
                request._customization.clear();
                request._listDetachedPart.clear();
                request._damage      = 0.0f;
                request._bSuppressed = SW_FALSE;
                continue;
            }
            const InventorySlot& item = pEquipSlot->_item;
            const ItemDef*       pDef = pCatalog != nullptr ? pCatalog->find( item._itemID ) : nullptr;
            const float32        worn = pDef != nullptr && pDef->_maxDurability > 0.0f ? 1.0f - MathUtil::saturate( item._durability / pDef->_maxDurability ) : 0.0f;
            request._customization    = item.getCustomization();
            request._listDetachedPart = item._listDetachedPart;
            request._damage           = ResolvedAppearance::snapDamage( MathUtil::max( item._damage, worn ) );
            request._bSuppressed      = pEquipSlot->_bSuppressed;
        }
    }

    bool CharacterAppearanceCatalog::load( const XMLNode& root, ValidationContext& context, string_view sourceName )
    {
        clear();
        const size_t errorCountBefore = context.getIssues().size();
        (void)AppearanceXMLUtil::reportUnknownAttributes( root, nullptr, 0, context, sourceName );
        /** 비공개 목록에 더하므로 함수 안의 형식으로 둔다. */
        struct CatalogReader
        {
            CharacterAppearanceCatalog& _catalog;
            string_view                 _sourceName;

            bool readPreset( const XMLNode& node, ValidationContext& context )
            {
                CharacterAppearanceDef def;
                AppearanceXMLUtil::readAttribute( node, "id", Requirement::Required, def._id, context, _sourceName );
                if ( def._id.empty() )
                    return true; // 빠진 id 는 위 읽기가 보고서에 남겼다
                if ( _catalog.findPreset( def._id ) != nullptr )
                {
                    context.addError( "Appearance.IDDuplicate", "%#: <CharacterAppearance> has a duplicate id '%#'", _sourceName, def._id.c_str() );
                    return true;
                }
                def._source = string( _sourceName );
                CharacterAppearanceInternal::readPreset( node, def, context, _sourceName );
                _catalog._listPreset.push_back( def );
                return true;
            }
        };
        using Element                          = XMLCatalogElement<CatalogReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&CatalogReader::readPreset>( "CharacterAppearance" ),
        };
        CatalogReader reader{ *this, sourceName };
        (void)XMLCatalogReadResult::readChildren( reader, root, context, kArrElement, XMLSourceText{ sourceName, {} } );
        return context.getIssues().size() == errorCountBefore;
    }

    bool CharacterAppearanceCatalog::loadPresetFromNode( const XMLNode& presetNode, ValidationContext& context, string_view sourceName )
    {
        const size_t errorCountBefore = context.getIssues().size();
        if ( presetNode.isNamed( "CharacterAppearance" ) == false )
        {
            context.addError( "Appearance.RootUnknown", "%#: a preset asset needs a <CharacterAppearance> root, got <%#>", sourceName, presetNode.getName() );
            return false;
        }
        CharacterAppearanceDef def;
        AppearanceXMLUtil::readAttribute( presetNode, "id", Requirement::Required, def._id, context, sourceName );
        if ( def._id.empty() )
            return false; // 빠진 id 는 위 읽기가 보고서에 남겼다
        def._source = string( sourceName );
        // 같은 출처를 다시 읽으면(다시 내보낸 파일) 바꾸고, 다른 출처의 같은 id 는 load 처럼 먼저 것을 둔다.
        CharacterAppearanceDef* pExisting = nullptr;
        for ( CharacterAppearanceDef& existing : _listPreset )
        {
            if ( existing._id == def._id )
                pExisting = &existing;
        }
        if ( pExisting != nullptr && pExisting->_source != def._source )
        {
            context.addError( "Appearance.IDDuplicate", "%#: <CharacterAppearance> id '%#' is already defined in '%#'", sourceName, def._id.c_str(), pExisting->_source.c_str() );
            return false;
        }
        CharacterAppearanceInternal::readPreset( presetNode, def, context, sourceName );
        if ( context.getIssues().size() != errorCountBefore )
            return false;
        if ( pExisting != nullptr )
        {
            *pExisting = std::move( def );
            return true;
        }
        _listPreset.push_back( std::move( def ) );
        return true;
    }

    expected<void> CharacterAppearanceCatalog::writePresetToNode( const CharacterAppearanceDef& def, const XMLNode& outNode )
    {
        using Internal = CharacterAppearanceInternal;
        if ( def._id.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a preset needs an id" } );
        for ( const CharacterAppearanceSlotDef& slot : def._listSlot )
        {
            if ( slot._customization.isEmpty() == false )
                return unexpected( Error{ ErrorKind::Unsupported, "the slot has item instance values, which a preset asset cannot carry yet", slot._slot.c_str() } );
        }
        outNode.appendAttribute( "id", def._id.c_str() );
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
            outNode.appendAttribute( "tags", string_view( tags ) );
        for ( const CharacterAppearanceValueDef& value : def._listValue )
        {
            Internal::writeValue( outNode, value );
        }
        for ( const hashed_string& setID : def._listSet )
        {
            outNode.appendChild( "Equip" ).appendAttribute( "set", setID.c_str() );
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

    const CharacterAppearanceDef* CharacterAppearanceCatalog::findPreset( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&CharacterAppearanceDef::_id>( _listPreset, id );
    }

    bool CharacterAppearanceCatalog::collectChain( const hashed_string& id, vector<const CharacterAppearanceDef*>& outListChain ) const
    {
        outListChain.clear();
        for ( const CharacterAppearanceDef* pDef = findPreset( id ); pDef != nullptr; pDef = pDef->_parent.empty() ? nullptr : findPreset( pDef->_parent ) )
        {
            for ( const CharacterAppearanceDef* pVisited : outListChain )
            {
                if ( pVisited == pDef )
                    return false; // 순환
            }
            outListChain.push_back( pDef );
            if ( pDef->_parent.empty() == false && findPreset( pDef->_parent ) == nullptr )
                return false; // 알 수 없는 부모
        }
        // 루트에서 잎 방향으로 처리한다.
        VectorUtil::reverse( outListChain );
        return outListChain.empty() == false;
    }

    bool CharacterAppearanceCatalog::mergeChain( const hashed_string& id, CharacterAppearanceDef& outMerged ) const
    {
        vector<const CharacterAppearanceDef*> listChain;
        if ( collectChain( id, listChain ) == false )
            return false;
        outMerged     = CharacterAppearanceDef{};
        outMerged._id = id;
        for ( const CharacterAppearanceDef* pLevel : listChain )
        {
            const CharacterAppearanceDef& level = *pLevel;
            if ( level._schema.empty() == false )
                outMerged._schema = level._schema;
            if ( level._bodyProfile.empty() == false )
                outMerged._bodyProfile = level._bodyProfile;
            if ( level._listSkinLayer.empty() == false )
                outMerged._listSkinLayer = level._listSkinLayer;
            CharacterAppearanceInternal::replaceIfGiven( outMerged._listBodyType, level._listBodyType );
            CharacterAppearanceInternal::replaceIfGiven( outMerged._listBodyShape, level._listBodyShape );
            CharacterAppearanceInternal::replaceIfGiven( outMerged._listFace, level._listFace );
            CharacterAppearanceInternal::replaceIfGiven( outMerged._listBody, level._listBody );
            for ( const TagID tag : level._tags.getTags() )
            {
                outMerged._tags.addTag( tag );
            }
            outMerged._listSet.insert( outMerged._listSet.end(), level._listSet.begin(), level._listSet.end() );
            for ( const CharacterAppearanceValueDef& value : level._listValue )
            {
                bool bReplaced = false;
                for ( CharacterAppearanceValueDef& existing : outMerged._listValue )
                {
                    if ( existing._parameter == value._parameter )
                    {
                        existing  = value;
                        bReplaced = true;
                    }
                }
                if ( bReplaced == false )
                    outMerged._listValue.push_back( value );
            }
            for ( const CharacterAppearanceSlotDef& slot : level._listSlot )
            {
                bool bReplaced = false;
                for ( CharacterAppearanceSlotDef& existing : outMerged._listSlot )
                {
                    if ( existing._slot == slot._slot )
                    {
                        existing  = slot;
                        bReplaced = true;
                    }
                }
                if ( bReplaced == false )
                    outMerged._listSlot.push_back( slot );
            }
            for ( const AppearanceSocketOverride& socketOverride : level._listSocketOverride )
            {
                bool bReplaced = false;
                for ( AppearanceSocketOverride& existing : outMerged._listSocketOverride )
                {
                    if ( existing._name == socketOverride._name )
                    {
                        existing  = socketOverride;
                        bReplaced = true;
                    }
                }
                if ( bReplaced == false )
                    outMerged._listSocketOverride.push_back( socketOverride );
            }
        }
        return true;
    }

    uint32 CharacterAppearanceCatalog::pickIndex( uint32 seed, uint64 keyHash, uint32 count )
    {
        if ( count <= 1 )
            return 0;
        const uint32 key = static_cast<uint32>( keyHash ) ^ RandomMix::mix32( static_cast<uint32>( keyHash >> 32 ) );
        return RandomMix::mix32( seed ^ RandomMix::mix32( key ) ) % count;
    }

    float32 CharacterAppearanceCatalog::pickUnit( uint32 seed, uint64 keyHash )
    {
        const uint32 key = static_cast<uint32>( keyHash ) ^ RandomMix::mix32( static_cast<uint32>( keyHash >> 32 ) );
        return RandomMix::toUnitFloat( RandomMix::mix32( seed ^ RandomMix::mix32( key ^ 0x68e31da4u ) ) );
    }

    bool CharacterAppearanceCatalog::expand( const hashed_string& id, uint32 seed, const SlotCatalog& slotTable, const EquipmentSetCatalog& sets, const CustomizationSchemaCatalog& schemas,
                                             CharacterAppearanceSpec& outSpec ) const
    {
        CharacterAppearanceDef merged;
        if ( mergeChain( id, merged ) == false )
            return false;
        using Internal              = CharacterAppearanceInternal;
        outSpec                     = CharacterAppearanceSpec{};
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
        vector<const CharacterAppearanceDef*> listChain;
        if ( collectChain( id, listChain ) == false )
            return false;
        vector<EquipmentSetPieceDef> listPiece;
        for ( const CharacterAppearanceDef* pLevel : listChain )
        {
            Internal::applySlotLayer( *pLevel, sets, seed, listPiece, outSpec );
        }
        return true;
    }
} // namespace sw
