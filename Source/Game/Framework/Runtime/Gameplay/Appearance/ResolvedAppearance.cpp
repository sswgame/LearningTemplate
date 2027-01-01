#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/ResolvedAppearance.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/unordered_set.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/FormatString.h"

#include "Engine/Gameplay/Behavior/ConditionRegistry.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    /** @brief `targetTag(Head, Helmet.FullFace)` 의 칸입니다. */
    REFLECT()
    struct AppearanceTargetTagParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _target{};
        PROPERTY( Required )
        TagID _tag{};
    };

    namespace
    {
        struct ResolvedAppearanceInternal
        {
            /** @brief 규칙 동작 하나의 판정입니다. 같은 대상을 두고 이긴 쪽을 담습니다. */
            struct Decision
            {
                const AppearanceRuleDef::Action* _pAction{ nullptr };
                const AppearanceRuleDef*         _pRule{ nullptr };
            };

            /** @brief 해석 중인 외형 하나입니다. 몸, 꾸미기 외형, 슬롯의 장비, 세트 완성 표현이 있습니다. */
            struct Entry
            {
                const ItemVisualDef*         _pVisual{ nullptr };
                const AppearanceSlotRequest* _pRequest{ nullptr }; ///< 슬롯의 장비일 때
                hashed_string                _owner{};
                hashed_string                _itemID{};
                hashed_string                _state{};
                hashed_string                _customVariant{};         ///< 꾸미기 고르기가 정한 메시 변형
                hashed_string                _customMaterialVariant{}; ///< 꾸미기 고르기가 정한 머티리얼 변형
                vector<hashed_string>        _listHiddenPart{};        ///< 규칙이 숨긴 부품(`<Hide target part>`) — 나머지 부품은 그린다
                uint8                        _bHidden{ SW_FALSE };

                /** @brief 고른 변형 @p variant 의 머티리얼(부품 전체), 구간 머티리얼, 머티리얼 값을 겁니다. 구간 이름은 로드가 부품의 구간인지 봤다(`Appearance.SectionUnknown`). */
                void applyVariantMaterials( const AppearancePartDef& part, const AppearancePartVariantDef& variant, ResolvedPart& inoutResolved, ResolvedAppearance& outValue ) const
                {
                    if ( variant._material.empty() == false )
                        setPartMaterial( inoutResolved, variant._material.getKey() );
                    for ( const AppearanceSectionDef& section : variant._listSection )
                    {
                        (void)setSectionMaterial( inoutResolved, section._name, section._material.getKey() );
                    }
                    for ( const AppearanceMaterialValueDef& value : variant._listMaterialValue )
                    {
                        addMaterialValue( outValue, _owner, part._name, value._section, value._name, value._value, ResolvedMaterialTarget::Parameter, 0 );
                    }
                }

                /**
                 * @brief 규칙의 머티리얼 교체(`<SwapMaterial>`)를 넓은 대상부터 좁은 대상 순으로 겁니다 — 주인 전체, 부품, 구간, 부품의 구간. 좁은 것이 넓은 것 위에 덮는다.
                 * @details 언리얼 Material Slot 덮어쓰기(슬롯 이름) · 유니티 `Renderer.materials`(서브메시 번호)와 같은 자리를 이름으로 짚는다. 대상이 다르면 충돌이 아니므로(`hasSameTarget`)
                 *          한 부품에 여러 교체가 함께 걸린다. 그 구간이 없는 부품은 건너뛰고 설명에 남긴다.
                 */
                void applyMaterialSwaps( const AppearancePartDef& part, const vector<Decision>& listDecision, ResolvedPart& inoutResolved, ResolvedAppearance& outValue ) const
                {
                    for ( int32 specificity = 0; specificity < 4; ++specificity )
                    {
                        for ( const Decision& decision : listDecision )
                        {
                            const AppearanceRuleDef::Action& action            = *decision._pAction;
                            const bool                       bTargets          = action._type == AppearanceRuleActionType::SwapMaterial && action._target == _owner && ( action._part.empty() || action._part == part._name );
                            const int32                      actionSpecificity = ( action._section.empty() ? 0 : 2 ) + ( action._part.empty() ? 0 : 1 );
                            if ( bTargets == false || actionSpecificity != specificity )
                                continue;
                            if ( action._section.empty() )
                            {
                                setPartMaterial( inoutResolved, action._value );
                                addTrace( outValue, AppearanceTraceStep::Rule, decision._pRule->_id, "material of '%#.%#' swapped to '%#'", _owner.c_str(), part._name.c_str(), action._value.c_str() );
                            }
                            else if ( setSectionMaterial( inoutResolved, action._section, action._value ) )
                            {
                                addTrace( outValue, AppearanceTraceStep::Rule, decision._pRule->_id, "material of '%#.%#' section '%#' swapped to '%#'", _owner.c_str(), part._name.c_str(), action._section.c_str(),
                                          action._value.c_str() );
                            }
                            else if ( action._part.empty() == false )
                            {
                                addTrace( outValue, AppearanceTraceStep::Rule, decision._pRule->_id, "part '%#.%#' has no section '%#' - material swap ignored", _owner.c_str(), part._name.c_str(), action._section.c_str() );
                            }
                        }
                    }
                }
            };

            /** @brief 외형 규칙의 조건(`targetTag` · `anyTag` · `occupied`)가 읽는 칸입니다. 규칙 판정에 든 외형 목록입니다. */
            struct AppearanceEntriesSlot
            {
                using Type                      = const vector<Entry>;
                static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "APRE" );
            };

            // 해석 결과의 해시는 상태 해시(`Hasher`)의 접는 규칙(이름은 소문자 글자, 실수는 -0 · NaN 정규화)을 따라 프로세스 · 기계가 달라도 같다.
            static void addPlacement( Hasher& inoutHasher, const AppearancePlacement& placement )
            {
                inoutHasher.add( static_cast<uint32>( placement._listSocket.size() ) );
                for ( const hashed_string& socket : placement._listSocket )
                {
                    inoutHasher.add( socket );
                }
                inoutHasher.add( placement._offset ).add( placement._rotation.radians() );
            }

            static void addSections( Hasher& inoutHasher, const ResolvedPart& part )
            {
                for ( const AppearanceSectionDef& section : part._listSection )
                {
                    inoutHasher.add( section._name ).add( section._material.getKey() ).add( section._lodDetail ).add( section._lodDropLevel );
                }
            }

            template <typename... Args>
            static void addTrace( ResolvedAppearance& outValue, AppearanceTraceStep step, const hashed_string& source, string_view format, Args&&... args )
            {
                utf8 arrBuffer[constant::buffer::kMax512];
                formatstring( arrBuffer, constant::buffer::kMax512, format, std::forward<Args>( args )... );
                ResolvedAppearance::TraceEntry entry;
                entry._step    = step;
                entry._source  = source;
                entry._message = arrBuffer;
                outValue._listTrace.push_back( entry );
            }

            static hashed_string prefixSocket( const hashed_string& owner, const hashed_string& socket )
            {
                if ( owner.empty() )
                    return socket;
                StringBuilder<constant::buffer::kMax256> name;
                name.appendFormat( "%#.%#", owner.c_str(), socket.c_str() );
                return hashed_string( name.view() );
            }

            static void setMorph( ResolvedAppearance& outValue, const hashed_string& owner, const hashed_string& name, float32 weight )
            {
                ResolvedAppearance::Morph* pMorph = VectorUtil::findIf( outValue._listMorph, [&owner, &name]( const ResolvedAppearance::Morph& morph )
                { return morph._owner == owner && morph._name == name; } );
                if ( pMorph == nullptr )
                    outValue._listMorph.push_back( ResolvedAppearance::Morph{ owner, name, weight } );
                else
                    pMorph->_weight = weight;
            }

            static void addMaterialValue( ResolvedAppearance& outValue, const hashed_string& owner, const hashed_string& part, const hashed_string& section, const hashed_string& name, const float4& value,
                                          ResolvedMaterialTarget target, int32 channel, ResolvedMaterialShape shape = ResolvedMaterialShape::Vector )
            {
                ResolvedAppearance::MaterialValue entry;
                entry._shape   = shape;
                entry._owner   = owner;
                entry._part    = part;
                entry._section = section;
                entry._name    = name;
                entry._value   = value;
                entry._target  = target;
                entry._channel = channel;
                outValue._listMaterialValue.push_back( entry );
            }

            /** @brief 숨길 영역을 더합니다. 중복은 해석 끝에서 한 번 거른다(`VectorUtil::removeRepeated` — 처음 나온 자리를 지킨다, 순서가 해시에 들어간다). */
            static void addHiddenRegion( ResolvedAppearance& outValue, const hashed_string& region ) { outValue._listHiddenRegion.push_back( region ); }

            /** @brief 주인 @p owner 의 항목입니다. 없으면 비어 있습니다. */
            static optional<int32> findEntry( const vector<Entry>& listEntry, const hashed_string& owner, bool bVisibleOnly )
            {
                for ( size_t index = 0; index < listEntry.size(); ++index )
                {
                    const Entry& entry   = listEntry[index];
                    const bool   bUsable = bVisibleOnly == false || entry._bHidden == SW_FALSE;
                    if ( entry._owner == owner && bUsable )
                        return static_cast<int32>( index );
                }
                return nullopt;
            }

            /** @brief 주인 항목 @p ownerIndex 의 외형입니다. 항목이 없으면(비었거나 범위 밖) nullptr 입니다. */
            static const ItemVisualDef* findOwnerVisual( const vector<Entry>& listEntry, optional<int32> ownerIndex )
            {
                const bool bInRange = ownerIndex.has_value() && *ownerIndex >= 0 && static_cast<size_t>( *ownerIndex ) < listEntry.size();
                return bInRange ? listEntry[static_cast<size_t>( *ownerIndex )]._pVisual : nullptr;
            }

            /** @brief 외형에 염색하지 않는 구간이 있으면 true 입니다 — 그런 외형의 염색은 구간마다 나눠 건다. */
            static bool hasUndyeableSection( const ItemVisualDef& visual )
            {
                return ContainerUtil::containsIf( visual._listPart, []( const AppearancePartDef& part )
                { return ContainerUtil::containsIf( part._listSection, []( const AppearanceSectionDef& section )
                  { return section._bDyeable == false; } ); } );
            }

            /**
             * @brief 머티리얼 드라이브의 값을 겁니다. 구간을 고르지 않는 드라이브는 주인 전체(부품 · 구간 빈 값)에 하나, 고르는 드라이브(`include` · `exclude` · 염색 제외 구간)는 맞는 구간마다 하나다.
             * @details 구간 별칭은 로드가 외형에 있는지 봤다(`Appearance.SectionTagUnknown`). 별칭이 하나도 맞지 않으면 아무 값도 걸지 않는다(그게 데이터의 뜻이다).
             */
            static void addDriveMaterialValue( ResolvedAppearance& outValue, const hashed_string& schemaOwner, const ItemVisualDef* pSchemaVisual, const vector<Entry>& listEntry,
                                               const CustomizationDriveDef& drive, const float4& value, ResolvedMaterialTarget target, ResolvedMaterialShape shape )
            {
                // 드라이브가 주인을 적으면(`owner="Hair"`) 몸 스키마의 고르기가 낸 항목이 받는다. 구간 고르기는 그 항목의 외형으로 한다 — 아직 없으면(뒤에 선언한 고르기) 주인 전체다.
                const bool            bDriveOwner = drive._owner.empty() == false;
                const hashed_string&  owner       = bDriveOwner ? drive._owner : schemaOwner;
                const optional<int32> ownerEntry  = bDriveOwner ? findEntry( listEntry, drive._owner, false ) : nullopt;
                const ItemVisualDef*  pVisual     = bDriveOwner ? findOwnerVisual( listEntry, ownerEntry ) : pSchemaVisual;
                const int32           channel     = target == ResolvedMaterialTarget::DyeChannel ? drive._channel : 0;
                // 염색 채널은 마스크 머티리얼의 `<target><channel>` 매개변수다(appearance_lit.hlsl 의 `_dye0` 천 · `_dye1` 가죽 · `_dye2` 금속).
                hashed_string name = drive._target;
                if ( target == ResolvedMaterialTarget::DyeChannel )
                {
                    StringBuilder<constant::buffer::kMax128> builder;
                    builder.appendFormat( "%#%#", drive._target.c_str(), channel );
                    name = hashed_string( builder.view() );
                }
                const bool bSplitBySection = pVisual != nullptr && ( drive.isSectionTargeted() || ( drive._type == CustomizationDriveType::DyeChannel && hasUndyeableSection( *pVisual ) ) );
                if ( bSplitBySection == false )
                {
                    addMaterialValue( outValue, owner, hashed_string{}, hashed_string{}, name, value, target, channel, shape );
                    return;
                }
                for ( const AppearancePartDef& part : pVisual->_listPart )
                {
                    for ( const AppearanceSectionDef& section : part._listSection )
                    {
                        if ( drive.isDrivenSection( section ) )
                            addMaterialValue( outValue, owner, part._name, section._name, name, value, target, channel, shape );
                    }
                }
            }

            /**
             * @brief 피부 층을 굽기 순서대로 냅니다. 모르는 층은 버리고 설명에 남기며(지워진 콘텐츠), 숨긴 층은 그리지 않는다. 값은 전송 정밀도로 맞추고 색은 종류의 견본 묶음으로 맞춘다.
             */
            static void emitSkinLayers( const AppearanceDatabase& database, const ExpandedAppearance& spec, ResolvedAppearance& outValue )
            {
                for ( const SkinLayerValue& given : spec._listSkinLayer )
                {
                    const SkinLayerDef* pDef = database.getSkinLayers().findLayer( given._layer );
                    if ( pDef == nullptr )
                    {
                        addTrace( outValue, AppearanceTraceStep::Customization, given._layer, "skin layer '%#' is unknown - dropped", given._layer.c_str() );
                        continue;
                    }
                    if ( given._bHidden == SW_TRUE )
                        continue;
                    ResolvedSkinLayer layer;
                    layer._value = given;
                    layer._value.quantize();
                    const CustomizationSchemaCatalog::Palette* pPalette = pDef->_palette.empty() ? nullptr : database.getSchemas().findPalette( pDef->_palette );
                    if ( pPalette != nullptr )
                    {
                        const float4 snapped = CustomizationParamDef::snapToSwatch( pPalette->_listSwatch, layer._value._color.toEncoded() ); // 견본은 꾸미기 색 매개변수와 같은 sRGB 값이다
                        layer._value._color  = SRGBColor{ snapped._x, snapped._y, snapped._z, snapped._w };
                    }
                    if ( pDef->_bPlaceable == false )
                    {
                        layer._value._offset   = float2{ 0.5f, 0.5f }; // 배치 없는 층은 피부 UV 그대로다
                        layer._value._scale    = float2{ 1.0f, 1.0f };
                        layer._value._rotation = Radians{};
                        layer._value._bMirror  = SW_FALSE;
                    }
                    layer._regionMin       = pDef->_regionMin;
                    layer._regionMax       = pDef->_regionMax;
                    layer._mask            = pDef->_mask.getKey();
                    layer._roughness       = pDef->_roughness;
                    layer._roughnessWeight = pDef->_roughnessWeight;
                    layer._metallic        = pDef->_metallic;
                    layer._metallicWeight  = pDef->_metallicWeight;
                    layer._smearResistance = pDef->_smearResistance;
                    layer._blend           = pDef->_blend;
                    layer._bPlaceable      = pDef->_bPlaceable ? SW_TRUE : SW_FALSE;
                    outValue._listSkinLayer.push_back( layer );
                }
            }

            /**
             * @brief 몸 채널 층을 모아 몸의 체형 축 값(`_listBoneProportion`, 주인이 빈 것)을 다시 씁니다. 바닥은 꾸미기 슬라이더, 그 위에 몸 프로필 층, 보이는 장비 층(슬롯 표 순서)을 우선순위로 얹는다.
             * @details 숨겨진 장비(점유 · 규칙 · 조건 · 플레이어 숨김)는 몸을 누르지 않는다 — 보이지 않는 갑옷이 가슴을 조이지 않는다.
             */
            static void applyBodyChannels( const AppearanceDatabase& database, const ExpandedAppearance& spec, const vector<Entry>& listEntry, ResolvedAppearance& outValue )
            {
                vector<BodyChannelLayerDef>    listLayer;
                const CharacterBodyProfileDef* pProfile = spec._bodyProfile.empty() ? nullptr : database.getBodyProfiles().findProfile( spec._bodyProfile );
                if ( pProfile != nullptr )
                    listLayer.insert( listLayer.end(), pProfile->_listChannel.begin(), pProfile->_listChannel.end() );
                for ( const Entry& entry : listEntry )
                {
                    if ( entry._bHidden == SW_TRUE || entry._pVisual == nullptr )
                        continue;
                    for ( const BodyChannelLayerDef& layer : entry._pVisual->_listBodyChannel )
                    {
                        listLayer.push_back( layer );
                        addTrace( outValue, AppearanceTraceStep::Output, entry._owner, "'%#' sets body channel '%#' (%# %#)", entry._pVisual->_id.c_str(), layer._name.c_str(), EnumNameCache::getEnumName( layer._blend ), layer._value );
                    }
                }
                if ( listLayer.empty() )
                    return;
                vector<BodyChannelLayerDef::Value> listValue;
                for ( const ResolvedAppearance::ResolvedBoneProportion& proportion : outValue._listBoneProportion )
                {
                    if ( proportion._owner.empty() )
                        listValue.push_back( BodyChannelLayerDef::Value{ proportion._name, proportion._value } );
                }
                BodyChannelLayerDef::blendLayers( span<const BodyChannelLayerDef>( listLayer.data(), listLayer.size() ), listValue );
                VectorUtil::removeIf( outValue._listBoneProportion, []( const ResolvedAppearance::ResolvedBoneProportion& proportion )
                { return proportion._owner.empty(); } );
                for ( const BodyChannelLayerDef::Value& value : listValue )
                {
                    outValue._listBoneProportion.push_back( ResolvedAppearance::ResolvedBoneProportion{ hashed_string{}, value._channel, value._value } );
                }
            }

            /** @brief 보이는 장비가 몸의 움직임에 하는 일(덮는 셋 · 끼는 몽타주)을 슬롯 표 순서로 모읍니다. 숨겨진 장비는 몸 채널처럼 빠진다. */
            static void collectMotions( const vector<Entry>& listEntry, ResolvedAppearance& outValue )
            {
                for ( const Entry& entry : listEntry )
                {
                    if ( entry._bHidden == SW_TRUE || entry._pVisual == nullptr )
                        continue;
                    const ItemVisualDef& visual = *entry._pVisual;
                    if ( visual._motionSet.empty() && visual._equipMontage.empty() )
                        continue;
                    outValue._listMotion.push_back( ResolvedAppearance::EquipmentMotion{ entry._owner, entry._itemID, visual._motionSet.getKey(), visual._equipMontage } );
                }
            }

            /**
             * @brief 꾸미기 값을 적용합니다. 슬라이더와 색은 모프, 본 비율, 머티리얼에 적용하고, 고르기는 변형과 외형에, 부착은 소켓 부착물에 적용합니다. @p ownerIndex 는 그 주인의 항목입니다.
             * @details 몸(주인이 빔)의 고르기 외형은 매개변수 이름을 주인으로 하는 새 항목이 된다. 아이템의 고르기 외형은 같은 주인으로 @p outListExtraVisual 에 담겨 나온다.
             */
            static void applyCustomization( const CustomizationSchemaDef& schema, const CustomizationValueSet& normalized, const hashed_string& owner, optional<int32> ownerIndex,
                                            const AppearanceDatabase& database, vector<Entry>& inoutListEntry, vector<const ItemVisualDef*>& outListExtraVisual,
                                            ResolvedAppearance& outValue )
            {
                for ( const CustomizationParamDef& param : schema._listParameter )
                {
                    const CustomizationValue* pValue = normalized.findValue( param._name );
                    if ( pValue == nullptr )
                        continue;
                    if ( param.isActive( schema, normalized ) == false )
                    {
                        addTrace( outValue, AppearanceTraceStep::Customization, param._name, "'%#' is inactive (condition not met)", param._name.c_str() );
                        continue;
                    }
                    switch ( param._type )
                    {
                        case CustomizationType::Slider:
                        case CustomizationType::Color:
                        {
                            for ( const CustomizationDriveDef& drive : param._listDrive )
                            {
                                const float32 driven = param.computeDriveValue( drive, pValue->_number._x );
                                switch ( drive._type )
                                {
                                    case CustomizationDriveType::Morph:
                                    {
                                        setMorph( outValue, owner, drive._target, driven );
                                        break;
                                    }
                                    case CustomizationDriveType::BoneProportion:
                                    {
                                        outValue._listBoneProportion.push_back( ResolvedAppearance::ResolvedBoneProportion{ owner, drive._target, driven } );
                                        break;
                                    }
                                    case CustomizationDriveType::MaterialScalar:
                                    {
                                        addDriveMaterialValue( outValue, owner, findOwnerVisual( inoutListEntry, ownerIndex ), inoutListEntry, drive, float4( driven, 0.0f, 0.0f, 0.0f ), ResolvedMaterialTarget::Parameter,
                                                               ResolvedMaterialShape::Scalar );
                                        break;
                                    }
                                    case CustomizationDriveType::MaterialColor:
                                    {
                                        addDriveMaterialValue( outValue, owner, findOwnerVisual( inoutListEntry, ownerIndex ), inoutListEntry, drive, pValue->_number, ResolvedMaterialTarget::Parameter, ResolvedMaterialShape::Vector );
                                        break;
                                    }
                                    case CustomizationDriveType::DyeChannel:
                                    {
                                        addDriveMaterialValue( outValue, owner, findOwnerVisual( inoutListEntry, ownerIndex ), inoutListEntry, drive, pValue->_number, ResolvedMaterialTarget::DyeChannel, ResolvedMaterialShape::Vector );
                                        break;
                                    }
                                    case CustomizationDriveType::PaletteSwap:
                                    {
                                        addMaterialValue( outValue, owner, hashed_string{}, hashed_string{}, drive._target, pValue->_number, ResolvedMaterialTarget::PaletteSwap, 0 );
                                        break;
                                    }
                                    case CustomizationDriveType::Count:
                                    {
                                        break;
                                    }
                                }
                            }
                            break;
                        }
                        case CustomizationType::Choice:
                        {
                            const CustomizationParamDef::OptionDef* pOption = param.findOption( pValue->_option );
                            if ( pOption == nullptr )
                                break;
                            if ( ownerIndex.has_value() && pOption->_variant.empty() == false )
                                inoutListEntry[static_cast<size_t>( *ownerIndex )]._customVariant = pOption->_variant;
                            if ( ownerIndex.has_value() && pOption->_materialVariant.empty() == false )
                                inoutListEntry[static_cast<size_t>( *ownerIndex )]._customMaterialVariant = pOption->_materialVariant;
                            const ItemVisualDef* pOptionVisual = pOption->_visual.empty() ? nullptr : database.getVisuals().findVisual( pOption->_visual );
                            if ( pOptionVisual == nullptr )
                                break;
                            if ( owner.empty() )
                            {
                                Entry entry;
                                entry._pVisual = pOptionVisual;
                                entry._owner   = param._name;
                                entry._state   = pOptionVisual->_defaultState;
                                inoutListEntry.push_back( entry );
                            }
                            else
                            {
                                outListExtraVisual.push_back( pOptionVisual );
                            }
                            break;
                        }
                        case CustomizationType::Attachment:
                        {
                            const CustomizationParamDef::OptionDef* pOption = param.findOption( pValue->_option );
                            if ( pOption == nullptr || pOption->_asset.empty() )
                                break;
                            ResolvedAppearance::Attachment attachment;
                            attachment._owner     = owner;
                            attachment._parameter = param._name;
                            attachment._option    = pOption->_name;
                            attachment._asset     = pOption->_asset;
                            attachment._placement._listSocket.push_back( prefixSocket( owner, param._socket ) );
                            attachment._placement._offset   = pOption->_offset;
                            attachment._placement._rotation = pOption->_rotation;
                            outValue._listAttachment.push_back( attachment );
                            break;
                        }
                        case CustomizationType::Count:
                        {
                            break;
                        }
                    }
                }
            }

            /** @brief 보이는 외형 중 하나가 태그를 가지면(주인을 주면 그 주인만) 참입니다. */
            static bool hasVisibleTag( const vector<Entry>& listEntry, const hashed_string* pOwner, TagID tag )
            {
                for ( const Entry& entry : listEntry )
                {
                    const bool bOwnerMatches = pOwner == nullptr || entry._owner == *pOwner;
                    const bool bShownMatch   = entry._bHidden == SW_FALSE && bOwnerMatches;
                    if ( bShownMatch && entry._pVisual->_tags.hasTag( tag ) )
                        return true;
                }
                return false;
            }

            static bool readTargetTag( const GameplayContext& context, const AppearanceTargetTagParams& args )
            {
                const vector<Entry>* pListEntry = context.find<AppearanceEntriesSlot>();
                return pListEntry != nullptr && hasVisibleTag( *pListEntry, &args._target, args._tag );
            }

            static bool readAnyTag( const GameplayContext& context, const ConditionTagParams& args )
            {
                const vector<Entry>* pListEntry = context.find<AppearanceEntriesSlot>();
                return pListEntry != nullptr && hasVisibleTag( *pListEntry, nullptr, args._tag );
            }

            static bool readOccupied( const GameplayContext& context, const ConditionNameParams& args )
            {
                const vector<Entry>* pListEntry = context.find<AppearanceEntriesSlot>();
                return pListEntry != nullptr && findEntry( *pListEntry, args._name, true ).has_value();
            }

            /** @brief 규칙의 숨김이 아닌 동작을 대상별 판정에 넣습니다. 우선순위가 높은 쪽이 이기고, 같으면 먼저 온 규칙이 이깁니다. 로드 단계에서 우선순위가 같은 충돌 짝을 막습니다. */
            static void decide( const AppearanceRuleDef& rule, const AppearanceRuleDef::Action& action, vector<Decision>& inoutListDecision, ResolvedAppearance& outValue )
            {
                for ( Decision& decision : inoutListDecision )
                {
                    if ( decision._pAction->hasSameTarget( action ) == false )
                        continue;
                    if ( rule._priority > decision._pRule->_priority )
                    {
                        addTrace( outValue, AppearanceTraceStep::Rule, decision._pRule->_id, "%# overridden by rule '%#' (priority %# > %#)", EnumNameCache::getEnumName( action._type ), rule._id.c_str(),
                                  rule._priority, decision._pRule->_priority );
                        decision._pAction = &action;
                        decision._pRule   = &rule;
                    }
                    else
                    {
                        addTrace( outValue, AppearanceTraceStep::Rule, rule._id, "%# overridden by rule '%#'", EnumNameCache::getEnumName( action._type ), decision._pRule->_id.c_str() );
                    }
                    return;
                }
                inoutListDecision.push_back( Decision{ &action, &rule } );
            }

            static const Decision* findDecision( const vector<Decision>& listDecision, AppearanceRuleActionType type, const hashed_string& owner, const hashed_string& part )
            {
                const Decision* pAllParts = nullptr;
                for ( const Decision& decision : listDecision )
                {
                    const AppearanceRuleDef::Action& action = *decision._pAction;
                    if ( action._type != type || action._target != owner )
                        continue;
                    if ( action._part == part && part.empty() == false )
                        return &decision;
                    if ( action._part.empty() )
                        pAllParts = &decision;
                }
                return pAllParts;
            }

            /** @brief 상태가 바꾼 부품 배치입니다. 상태가 없거나 그 부품의 배치가 없으면 부품의 기본 배치입니다. */
            static AppearancePlacement findPartPlacement( const AppearanceStateDef* pState, const AppearancePartDef& part )
            {
                AppearancePlacement placement = static_cast<const AppearancePlacement&>( part );
                if ( pState == nullptr )
                    return placement;
                for ( const AppearanceStatePlacementDef& statePlacement : pState->_listPlacement )
                {
                    if ( statePlacement._part == part._name )
                        placement = static_cast<const AppearancePlacement&>( statePlacement );
                }
                return placement;
            }

            /** @brief 맞아서 떨어지거나 피해 단계로 부서진 부품이면 떨어진 부품으로 내보내고 true 입니다. */
            static bool emitDetachedPart( const ItemVisualDef& visual, const Entry& entry, const AppearancePartDef& part, const AppearancePlacement& placement, int32 stageIndex,
                                          ResolvedAppearance& outValue )
            {
                const bool            bHitOff    = entry._pRequest != nullptr && VectorUtil::contains( entry._pRequest->_listDetachedPart, part._name );
                const optional<int32> breakIndex = part._breakStage.empty() ? optional<int32>{} : visual.findDamageStageIndex( part._breakStage );
                const bool            bStageOff  = breakIndex.has_value() && stageIndex >= *breakIndex;
                const bool            bBreakable = part.getBreakMode() != AppearanceBreakMode::None;
                if ( bHitOff && bBreakable == false )
                    addTrace( outValue, AppearanceTraceStep::Damage, entry._owner, "part '%#' is not breakable - detach request ignored", part._name.c_str() );
                const bool bDetached = bBreakable && ( bHitOff || bStageOff );
                if ( bDetached == false )
                    return false;
                ResolvedDetachedPart detached;
                detached._owner            = entry._owner;
                detached._itemID           = entry._itemID;
                detached._partName         = part._name;
                detached._asset            = part._asset;
                detached._impulse          = part._breakImpulse;
                detached._placement        = placement;
                detached._breakMode        = part.getBreakMode();
                detached._severRegion      = part._severRegion;
                detached._breakStrain      = part._breakStrain;
                detached._bFromDamageStage = bHitOff ? SW_FALSE : SW_TRUE;
                outValue._listDetachedPart.push_back( detached );
                addTrace( outValue, AppearanceTraceStep::Damage, entry._owner, "part '%#' broke off (%#)", part._name.c_str(), bHitOff ? "hit" : "damage stage" );
                return true;
            }

            /** @brief 몸 변형 부품의 모프, 머티리얼 값, 숨김 영역을 몸(주인이 빔)에 적용합니다. */
            static void emitBodyModification( const ItemVisualDef& visual, const Entry& entry, const AppearancePartDef& part, ResolvedAppearance& outValue )
            {
                for ( const AppearanceMorphDef& morph : part._listMorph )
                {
                    setMorph( outValue, hashed_string{}, morph._name, morph._weight );
                }
                for ( const AppearanceMaterialValueDef& value : part._listMaterialValue )
                {
                    addMaterialValue( outValue, hashed_string{}, hashed_string{}, value._section, value._name, value._value, ResolvedMaterialTarget::Parameter, 0 );
                }
                for ( const hashed_string& region : part._listHiddenRegion )
                {
                    addHiddenRegion( outValue, region );
                    addTrace( outValue, AppearanceTraceStep::Output, entry._owner, "body region '%#' hidden by '%#'", region.c_str(), visual._id.c_str() );
                }
            }

            /**
             * @brief 보이는 부품 하나를 해석합니다. 메시 변형, 머티리얼 변형, 규칙의 메시와 머티리얼 교체를 적용합니다.
             * @details 메시 변형의 우선순위는 규칙, 피해 단계, 꾸미기 순이다. 부품에 없는 변형 이름은 그 부품에 아무 영향을 주지 않는다.
             */
            static ResolvedPart resolvePart( const ItemVisualDef& visual, const Entry& entry, const AppearancePartDef& part, const AppearancePlacement& placement,
                                             const AppearanceDamageLevelDef* pStage, const Decision* pRuleVariant, const vector<Decision>& listDecision,
                                             ResolvedAppearance& outValue )
            {
                ResolvedPart resolved;
                resolved._owner        = entry._owner;
                resolved._itemID       = entry._itemID;
                resolved._visualID     = visual._id;
                resolved._partName     = part._name;
                resolved._type         = part._type;
                resolved._asset        = part._asset;
                resolved._material     = part._material.getKey();
                resolved._listSection  = part._listSection;
                resolved._skeleton     = part._skeleton.getKey();
                resolved._socketSet    = part._socketSet.getKey();
                resolved._rig          = part._rig.getKey();
                resolved._fit          = part._fit.getKey();
                resolved._fitTables    = part._fitTables.getKey();
                resolved._bodyShapes   = part._bodyShapes.getKey();
                resolved._layer        = part._layer;
                resolved._lodDetail    = part._lodDetail;
                resolved._lodDropLevel = part._lodDropLevel;
                resolved._renderFlags  = part._renderFlags;
                resolved._bDeforms     = part.canDeform() ? SW_TRUE : SW_FALSE;
                resolved._state        = entry._state;
                resolved._placement    = placement;
                resolved._damageStage  = pStage != nullptr ? pStage->_name : hashed_string{};

                hashed_string variant = entry._customVariant;
                if ( pStage != nullptr )
                {
                    for ( const AppearanceStageVariantDef& stageVariant : pStage->_listVariant )
                    {
                        if ( stageVariant._part == part._name )
                            variant = stageVariant._variant;
                    }
                }
                if ( pRuleVariant != nullptr )
                    variant = pRuleVariant->_pAction->_name;
                const AppearancePartVariantDef* pVariant = variant.empty() ? nullptr : part.findVariant( variant );
                if ( pVariant != nullptr )
                {
                    resolved._variant = pVariant->_name;
                    if ( pVariant->_asset.empty() == false )
                        resolved._asset = pVariant->_asset;
                    if ( pVariant->_skeleton.empty() == false )
                        resolved._skeleton = pVariant->_skeleton.getKey();
                    entry.applyVariantMaterials( part, *pVariant, resolved, outValue );
                }
                const AppearancePartVariantDef* pMaterialVariant = entry._customMaterialVariant.empty() ? nullptr : part.findMaterialVariant( entry._customMaterialVariant );
                if ( pMaterialVariant != nullptr )
                {
                    resolved._materialVariant = pMaterialVariant->_name;
                    entry.applyVariantMaterials( part, *pMaterialVariant, resolved, outValue );
                }
                const Decision* pSwapMesh = findDecision( listDecision, AppearanceRuleActionType::SwapMesh, entry._owner, part._name );
                if ( pSwapMesh != nullptr )
                {
                    resolved._asset = pSwapMesh->_pAction->_value;
                    addTrace( outValue, AppearanceTraceStep::Rule, pSwapMesh->_pRule->_id, "mesh of '%#.%#' swapped to '%#'", entry._owner.c_str(), part._name.c_str(), resolved._asset.c_str() );
                }
                entry.applyMaterialSwaps( part, listDecision, resolved, outValue );
                return resolved;
            }

            /** @brief 부품 머티리얼을 바꿉니다. 구간이 있는 부품은 모든 구간의 것을 바꾼다(부품 머티리얼과 구간은 함께 쓰지 않는다 — `Appearance.SectionWithPartMaterial`). */
            static void setPartMaterial( ResolvedPart& inoutPart, const hashed_string& material )
            {
                if ( inoutPart._listSection.empty() )
                {
                    inoutPart._material = material;
                    return;
                }
                for ( AppearanceSectionDef& section : inoutPart._listSection )
                {
                    section._material = material.view();
                }
            }

            /** @brief 이름이 @p section 인 구간의 머티리얼을 바꿉니다. 부품에 그 구간이 없으면 false 입니다. */
            static bool setSectionMaterial( ResolvedPart& inoutPart, const hashed_string& section, const hashed_string& material )
            {
                AppearanceSectionDef* pSection = VectorUtil::findBy<&AppearanceSectionDef::_name>( inoutPart._listSection, section );
                if ( pSection == nullptr )
                    return false;
                pSection->_material = material.view();
                return true;
            }

            /**
             * @brief 모은 몸 채널 값으로 부품 머티리얼 스칼라(`<ChannelMaterial>`)를 겁니다. 몸 채널을 모은 뒤(`applyBodyChannels`) 부른다 — 장비 층까지 얹은 값이 닿는다.
             * @details 나온 부품(`_listPart`)에만 건다 — 숨긴 부품 · 숨긴 항목은 값을 받지 않는다. 모은 값에 없는 채널은 중립 0 이다.
             */
            static void applyChannelMaterials( const vector<Entry>& listEntry, ResolvedAppearance& outValue )
            {
                for ( const Entry& entry : listEntry )
                {
                    if ( entry._bHidden == SW_TRUE || entry._pVisual == nullptr )
                        continue;
                    for ( const AppearancePartDef& part : entry._pVisual->_listPart )
                    {
                        if ( part._listChannelMaterial.empty() )
                            continue;
                        const bool bEmitted = ContainerUtil::containsIf( outValue._listPart, [&]( const ResolvedPart& resolved )
                        { return resolved._owner == entry._owner && resolved._partName == part._name; } );
                        if ( bEmitted == false )
                            continue;
                        for ( const AppearanceChannelMaterialDef& channelMaterial : part._listChannelMaterial )
                        {
                            float32 channelValue = 0.0f;
                            for ( const ResolvedAppearance::ResolvedBoneProportion& proportion : outValue._listBoneProportion )
                            {
                                if ( proportion._owner.empty() && proportion._name == channelMaterial._channel )
                                    channelValue = proportion._value;
                            }
                            VectorUtil::addUnique( outValue._listMaterialChannel, channelMaterial._channel );
                            const float32 value = channelMaterial.computeValue( channelValue );
                            addMaterialValue( outValue, entry._owner, part._name, hashed_string{}, channelMaterial._name, float4( value, 0.0f, 0.0f, 0.0f ), ResolvedMaterialTarget::Parameter, 0,
                                              ResolvedMaterialShape::Scalar );
                            addTrace( outValue, AppearanceTraceStep::Output, entry._owner, "body channel '%#' = %# sets '%#' of part '%#' to %#", channelMaterial._channel.c_str(), channelValue,
                                      channelMaterial._name.c_str(), part._name.c_str(), value );
                        }
                    }
                }
            }

            static void emitParts( const ItemVisualDef& visual, const Entry& entry, int32 stageIndex, const vector<Decision>& listDecision, ResolvedAppearance& outValue )
            {
                const AppearanceStateDef*       pState       = visual.findState( entry._state );
                const AppearanceDamageLevelDef* pStage       = stageIndex >= 0 ? &visual._listDamageStage[static_cast<size_t>( stageIndex )] : nullptr;
                const Decision*                 pRuleVariant = findDecision( listDecision, AppearanceRuleActionType::ChooseVariant, entry._owner, hashed_string{} );
                for ( const AppearancePartDef& part : visual._listPart )
                {
                    if ( pState != nullptr && VectorUtil::contains( pState->_listHiddenPart, part._name ) )
                        continue;
                    if ( VectorUtil::contains( entry._listHiddenPart, part._name ) )
                        continue;
                    const AppearancePlacement placement = findPartPlacement( pState, part );
                    if ( emitDetachedPart( visual, entry, part, placement, stageIndex, outValue ) )
                        continue;
                    if ( part._type == AppearancePartType::BodyModification )
                    {
                        emitBodyModification( visual, entry, part, outValue );
                        continue;
                    }
                    const ResolvedPart resolved = resolvePart( visual, entry, part, placement, pStage, pRuleVariant, listDecision, outValue );
                    if ( resolved._socketSet.empty() == false )
                        outValue._listSocketSource.push_back( ResolvedAppearance::SocketSource{ entry._owner, part._name, part._socketSet.getKey() } );
                    outValue._listPart.push_back( resolved );
                }
                if ( pStage != nullptr )
                {
                    for ( const AppearanceMaterialValueDef& value : pStage->_listMaterialValue )
                    {
                        addMaterialValue( outValue, entry._owner, value._part, value._section, value._name, value._value, ResolvedMaterialTarget::Parameter, 0 );
                    }
                }
            }

            static void emitEntry( const AppearanceDatabase& database, Entry& inoutEntry, vector<Entry>& inoutListEntry, int32 entryIndex, const vector<Decision>& listDecision,
                                   ResolvedAppearance& outValue )
            {
                const ItemVisualDef& visual = *inoutEntry._pVisual;
                if ( inoutEntry._state.empty() == false && visual.findState( inoutEntry._state ) == nullptr )
                {
                    addTrace( outValue, AppearanceTraceStep::Output, inoutEntry._owner, "visual '%#' has no state '%#' - default state used", visual._id.c_str(), inoutEntry._state.c_str() );
                    inoutEntry._state = visual._defaultState;
                }
                vector<const ItemVisualDef*>  listExtraVisual;
                const AppearanceSlotRequest*  pRequest = inoutEntry._pRequest;
                const CustomizationSchemaDef* pSchema  = database.findVisualSchema( &visual );
                if ( pRequest != nullptr && pSchema != nullptr )
                    applyCustomization( *pSchema, normalizeValues( *pSchema, pRequest->_customization, inoutEntry._owner, outValue ), inoutEntry._owner, entryIndex, database, inoutListEntry, listExtraVisual, outValue );
                const Entry entry      = inoutListEntry[static_cast<size_t>( entryIndex )];
                int32       stageIndex = constant::InvalidIndex::kInt32;
                if ( pRequest != nullptr )
                {
                    stageIndex = visual.computeDamageStageIndex( ResolvedAppearance::snapDamage( pRequest->_damage ) );
                    if ( stageIndex >= 0 )
                        addTrace( outValue, AppearanceTraceStep::Damage, entry._owner, "damage stage '%#'", visual._listDamageStage[static_cast<size_t>( stageIndex )]._name.c_str() );
                }
                emitParts( visual, entry, stageIndex, listDecision, outValue );
                for ( const ItemVisualDef* pExtraVisual : listExtraVisual )
                {
                    Entry extra  = entry;
                    extra._state = pExtraVisual->_defaultState;
                    emitParts( *pExtraVisual, extra, constant::InvalidIndex::kInt32, listDecision, outValue );
                }
            }

            /**
             * @brief @p values 를 스키마의 지금 판으로 정규화하고, 올리지 못한 판(더 새 판 — 그때는 스키마 기본값)과 버린 값을 추적에 남깁니다.
             * @details 해석은 실패하지 않는다(콘텐츠가 바뀌어도 모습은 나와야 한다). 원본 값은 그대로라 새 빌드 · 콘텐츠가 다시 읽으면 그 값이 돌아온다.
             */
            static CustomizationValueSet normalizeValues( const CustomizationSchemaDef& schema, const CustomizationValueSet& values, const hashed_string& owner, ResolvedAppearance& outValue )
            {
                CustomizationValueSet normalized;
                vector<hashed_string> listDropped;
                const expected<void>  result = schema.normalize( values, normalized, &listDropped );
                if ( result.has_value() == false )
                {
                    addTrace( outValue, AppearanceTraceStep::Customization, owner, "values of schema '%#' version %# cannot be migrated to version %# (%#) - schema defaults used", schema._id.c_str(),
                              values.getSchemaVersion().value_or( 0 ), schema.getVersion(), result.error() );
                }
                for ( const hashed_string& dropped : listDropped )
                {
                    addTrace( outValue, AppearanceTraceStep::Customization, dropped, "'%#' is not in schema '%#' - dropped (owner '%#')", dropped.c_str(), schema._id.c_str(), owner.c_str() );
                }
                return normalized;
            }

            /** @brief 1 단계입니다. 몸 항목을 넣고 캐릭터 꾸미기를 적용합니다. */
            static void addBodyEntries( const AppearanceDatabase& database, const ExpandedAppearance& spec, vector<Entry>& inoutListEntry, ResolvedAppearance& outValue )
            {
                optional<int32>      bodyIndex;
                const ItemVisualDef* pBody = database.getVisuals().findVisual( spec._bodyVisual );
                if ( pBody != nullptr )
                {
                    Entry body;
                    body._pVisual = pBody;
                    body._state   = pBody->_defaultState;
                    inoutListEntry.push_back( body );
                    bodyIndex = static_cast<int32>( inoutListEntry.size() ) - 1;
                }
                const CustomizationSchemaDef* pSchema = database.getSchemas().findSchema( spec._schema );
                if ( pSchema == nullptr )
                    return;
                vector<const ItemVisualDef*> listUnused;
                applyCustomization( *pSchema, normalizeValues( *pSchema, spec._customization, hashed_string{}, outValue ), hashed_string{}, bodyIndex, database, inoutListEntry, listUnused, outValue );
            }

            /** @brief 2 단계입니다. 슬롯마다 장비 항목을 넣습니다. 형상 변경(transmog)과 조건이 깨진 장비의 숨김을 여기서 정합니다. */
            static void addSlotEntries( const AppearanceDatabase& database, const ExpandedAppearance& spec, vector<Entry>& inoutListEntry, ResolvedAppearance& outValue )
            {
                const ItemCatalog& itemCatalog = database.requireItemCatalog();
                // 슬롯 표 순서로 본다 — 요청 목록의 순서(입은 순서 · 덮어쓰기가 뒤에 붙인 칸)가 점유 판정 · 출력 순서 · 메시 해시를 바꾸지 않게(A → B 와 B → A 가 같은 결과).
                // 표에 없는 칸은 표의 칸 뒤에 요청 순서대로 둔다.
                vector<const AppearanceSlotRequest*> listOrdered;
                for ( const AppearanceSlotRequest& request : spec._listSlot )
                {
                    listOrdered.push_back( &request );
                }
                const SlotCatalog& slotTable = database.getSlotCatalog();
                VectorUtil::sort<SortStability::Stable>( listOrdered, [&slotTable]( const AppearanceSlotRequest* pLeft, const AppearanceSlotRequest* pRight )
                {
                    return slotTable.findSlotIndex( pLeft->_slot ).value_or( MathUtil::kMaxInt32 ) < slotTable.findSlotIndex( pRight->_slot ).value_or( MathUtil::kMaxInt32 );
                } );
                for ( const AppearanceSlotRequest* pOrdered : listOrdered )
                {
                    const AppearanceSlotRequest& request = *pOrdered;
                    if ( request._itemID.empty() )
                        continue;
                    outValue._listSlotItem.push_back( AppearanceSlotItem{ request._slot, request._itemID } );
                    const ItemDef*       pItem    = itemCatalog.find( request._itemID );
                    const hashed_string  visualID = request._visibleVisual.empty() == false ? request._visibleVisual : ( pItem != nullptr ? pItem->_visualID : hashed_string{} );
                    const ItemVisualDef* pVisual  = database.getVisuals().findVisualForBody( visualID, spec._bodyVisual ); // 골격이 다른 몸은 그 몸의 외형(`<ForBody>`)
                    if ( pVisual == nullptr )
                    {
                        addTrace( outValue, AppearanceTraceStep::Output, request._slot, "item '%#' has no visual", request._itemID.c_str() );
                        continue;
                    }
                    Entry entry;
                    entry._pVisual  = pVisual;
                    entry._pRequest = &request;
                    entry._owner    = request._slot;
                    entry._itemID   = request._itemID;
                    entry._state    = request._state.empty() ? pVisual->_defaultState : request._state;
                    if ( request._visibleVisual.empty() == false )
                        addTrace( outValue, AppearanceTraceStep::Output, request._slot, "'%#' shows visual '%#' (transmog)", request._itemID.c_str(), visualID.c_str() );
                    if ( request._bSuppressed == SW_TRUE )
                    {
                        entry._bHidden = SW_TRUE;
                        addTrace( outValue, AppearanceTraceStep::Output, request._slot, "'%#' hidden - its equip condition is broken", request._itemID.c_str() );
                    }
                    else if ( request._bHiddenByPlayer == SW_TRUE )
                    {
                        entry._bHidden = SW_TRUE;
                        addTrace( outValue, AppearanceTraceStep::Output, request._slot, "'%#' hidden by the player", request._itemID.c_str() );
                    }
                    inoutListEntry.push_back( entry );
                }
            }

            /** @brief 3 단계입니다. 슬롯 점유를 테이블 순서대로 보며, 먼저 보이는 장비의 점유가 이깁니다. */
            static void applyOccupancy( const AppearanceDatabase& database, vector<Entry>& inoutListEntry, ResolvedAppearance& outValue )
            {
                for ( size_t index = 0; index < inoutListEntry.size(); ++index )
                {
                    const Entry& occupier      = inoutListEntry[index];
                    const bool   bSkipOccupier = occupier._pRequest == nullptr || occupier._bHidden == SW_TRUE || occupier._pVisual->_occupancy.empty();
                    if ( bSkipOccupier )
                        continue;
                    const SlotOccupancyDef* pOccupancy = database.getSlotCatalog().findOccupancy( occupier._pVisual->_occupancy );
                    if ( pOccupancy == nullptr )
                        continue;
                    for ( const hashed_string& slot : pOccupancy->_listSlot )
                    {
                        const optional<int32> otherIndex = slot == occupier._owner ? nullopt : findEntry( inoutListEntry, slot, true );
                        if ( otherIndex.has_value() == false )
                            continue;
                        inoutListEntry[static_cast<size_t>( *otherIndex )]._bHidden = SW_TRUE;
                        addTrace( outValue, AppearanceTraceStep::Occupancy, occupier._owner, "'%#' occupies slot '%#' - '%#' hidden", occupier._itemID.c_str(), slot.c_str(),
                                  inoutListEntry[static_cast<size_t>( *otherIndex )]._itemID.c_str() );
                    }
                }
            }

            /** @brief 4 단계입니다. 세트 완성 표현을 요청된 아이템으로 판정합니다. 숨김 정책으로 꺼진 장비는 세지 않습니다. */
            static void applySetCompletion( const AppearanceDatabase& database, const ExpandedAppearance& spec, vector<Entry>& inoutListEntry, ResolvedAppearance& outValue )
            {
                for ( const EquipmentSetDef& set : database.getSets().getSets() )
                {
                    const ItemVisualDef* pCompleteVisual = set._completeVisual.empty() ? nullptr : database.getVisuals().findVisualForBody( set._completeVisual, spec._bodyVisual );
                    if ( pCompleteVisual == nullptr )
                        continue;
                    const EquipmentSetProgress progress = database.getSets().computeProgressWith( set, spec._bodyType, [&spec]( const hashed_string& slot )
                    {
                        const AppearanceSlotRequest* pRequest = spec.findSlot( slot );
                        return pRequest == nullptr || pRequest->_bSuppressed == SW_TRUE ? hashed_string{} : pRequest->_itemID;
                    } );
                    if ( progress.isComplete() == false )
                        continue;
                    for ( const hashed_string& slot : set._listCompleteSlot )
                    {
                        const optional<int32> replacedIndex = findEntry( inoutListEntry, slot, true );
                        if ( replacedIndex.has_value() )
                            inoutListEntry[static_cast<size_t>( *replacedIndex )]._bHidden = SW_TRUE;
                    }
                    Entry complete;
                    complete._pVisual = pCompleteVisual;
                    complete._owner   = set._listCompleteSlot.front();
                    complete._state   = pCompleteVisual->_defaultState;
                    inoutListEntry.push_back( complete );
                    addTrace( outValue, AppearanceTraceStep::SetComplete, set._id, "set complete - visual '%#' replaces %# slot(s)", set._completeVisual.c_str(),
                              static_cast<int32>( set._listCompleteSlot.size() ) );
                }
            }

            /**
             * @brief 5 단계입니다. 규칙을 판정하고, 숨김 동작은 바로 적용하며, 나머지 동작은 대상별 판정 @p outListDecision 에 모읍니다.
             * @details 조건은 지금의 목록(점유와 세트 처리 뒤, 규칙 동작 전)으로만 판정한다. 그래서 규칙끼리 서로의 숨김에 영향을 주지 않는다.
             */
            static void applyRules( const AppearanceDatabase& database, const ExpandedAppearance& spec, vector<Entry>& inoutListEntry, vector<Decision>& outListDecision,
                                    ResolvedAppearance& outValue )
            {
                const vector<Entry>              listSnapshot = inoutListEntry;
                vector<const AppearanceRuleDef*> listFired;
                GameplayContext                  world; // 조건은 읽기만 하므로 규칙마다 다시 채우지 않고 한 번 만든다
                world.set<AppearanceEntriesSlot>( &listSnapshot );
                world.set<SubjectTagsSlot>( &spec._tags );
                world.set<BodyShapeContextKey>( &spec._bodyShape );
                world.set<BodyTypeContextKey>( &spec._bodyType );
                for ( const AppearanceRuleDef& rule : database.getRules().getRules() )
                {
                    bool bFires = true;
                    for ( const AppearanceRuleDef::Condition& condition : rule._listCondition )
                    {
                        bFires = bFires && condition._expr.evaluate( world );
                    }
                    if ( bFires == false )
                        continue;
                    listFired.push_back( &rule );
                    addTrace( outValue, AppearanceTraceStep::Rule, rule._id, "fired (priority %#)", rule._priority );
                    for ( const AppearanceRuleDef::Action& action : rule._listAction )
                    {
                        if ( action.isHide() == false )
                            decide( rule, action, outListDecision, outValue );
                    }
                }
                // 숨김은 합집합이라 결과는 순서와 상관없지만, 같은 부품을 여럿이 숨기면 우선순위가 높은 규칙이 숨긴 이유가 된다(데이터 파일의 적힌 순서가 아니다).
                // 같은 우선순위는 id 순 — 이유가 데이터 편집 순서로 흔들리지 않는다.
                VectorUtil::sort<SortStability::Stable>( listFired, []( const AppearanceRuleDef* pLeft, const AppearanceRuleDef* pRight )
                { return pLeft->_priority != pRight->_priority ? pLeft->_priority > pRight->_priority : pLeft->_id.lexicalLess( pRight->_id ); } );
                for ( const AppearanceRuleDef* pRule : listFired )
                {
                    for ( const AppearanceRuleDef::Action& action : pRule->_listAction )
                    {
                        if ( action._type == AppearanceRuleActionType::HideRegion )
                        {
                            addHiddenRegion( outValue, action._name );
                            addTrace( outValue, AppearanceTraceStep::Rule, pRule->_id, "body region '%#' hidden", action._name.c_str() );
                            continue;
                        }
                        if ( action.isHide() == false )
                            continue;
                        for ( Entry& entry : inoutListEntry )
                        {
                            const bool bPartOnly = action._type == AppearanceRuleActionType::HideTarget && action._part.empty() == false;
                            if ( bPartOnly )
                            {
                                if ( entry._owner == action._target && VectorUtil::addUnique( entry._listHiddenPart, action._part ) )
                                {
                                    outValue._listHiddenByRule.push_back( ResolvedAppearance::HiddenPart{ entry._owner, action._part, pRule->_id } );
                                    addTrace( outValue, AppearanceTraceStep::Rule, pRule->_id, "part '%#.%#' hidden", entry._owner.c_str(), action._part.c_str() );
                                }
                                continue;
                            }
                            const bool bMatches   = action._type == AppearanceRuleActionType::HideTarget ? entry._owner == action._target : entry._pVisual->_tags.hasTag( action._tag );
                            const bool bHideEntry = bMatches && entry._bHidden == SW_FALSE && entry._owner.empty() == false;
                            if ( bHideEntry )
                            {
                                entry._bHidden = SW_TRUE;
                                outValue._listHiddenByRule.push_back( ResolvedAppearance::HiddenPart{ entry._owner, hashed_string{}, pRule->_id } );
                                addTrace( outValue, AppearanceTraceStep::Rule, pRule->_id, "'%#' hidden", entry._owner.c_str() );
                            }
                        }
                    }
                }
            }

            /** @brief 부품 밖으로 나가는 판정(모프, 고른 변형의 기록, 소켓 덮어쓰기)을 출력에 적용합니다. 소켓 덮어쓰기는 요청의 것 위에 같은 이름을 바꿉니다. */
            static void emitDecisions( const ExpandedAppearance& spec, const vector<Decision>& listDecision, ResolvedAppearance& outValue )
            {
                for ( const Decision& decision : listDecision )
                {
                    const AppearanceRuleDef::Action& action = *decision._pAction;
                    if ( action._type == AppearanceRuleActionType::ApplyMorph )
                    {
                        setMorph( outValue, action._target, action._name, action._weight );
                        addTrace( outValue, AppearanceTraceStep::Rule, decision._pRule->_id, "morph '%#' = %#", action._name.c_str(), action._weight );
                    }
                    else if ( action._type == AppearanceRuleActionType::ChooseVariant )
                    {
                        addTrace( outValue, AppearanceTraceStep::Rule, decision._pRule->_id, "variant '%#' chosen for '%#'", action._name.c_str(), action._target.c_str() );
                    }
                    else if ( action._type == AppearanceRuleActionType::MaterialValue )
                    {
                        // 부품 · 피해 단계 · 꾸미기 값 뒤에 넣는다 — 같은 매개변수면 규칙이 이긴다(적용은 목록 순서다).
                        addMaterialValue( outValue, action._target, action._part, action._section, action._name, action._materialValue, ResolvedMaterialTarget::Parameter, 0 );
                        addTrace( outValue, AppearanceTraceStep::Rule, decision._pRule->_id, "material value '%#' set on '%#.%#' section '%#'", action._name.c_str(), action._target.c_str(), action._part.c_str(),
                                  action._section.c_str() );
                    }
                }
                outValue._listSocketOverride = spec._listSocketOverride;
                for ( const Decision& decision : listDecision )
                {
                    const AppearanceRuleDef::Action& action = *decision._pAction;
                    if ( action._type != AppearanceRuleActionType::OverrideSocket )
                        continue;
                    AppearanceSocketOverride socketOverride;
                    socketOverride._name      = action._name;
                    socketOverride._placement = action._placement;
                    VectorUtil::upsertBy<&AppearanceSocketOverride::_name>( outValue._listSocketOverride, socketOverride );
                    addTrace( outValue, AppearanceTraceStep::Rule, decision._pRule->_id, "socket '%#' overridden", action._name.c_str() );
                }
            }
        };
    } // namespace

    SW_CONDITION( targetTag, AppearanceTargetTagParams, &ResolvedAppearanceInternal::readTargetTag );
    SW_CONDITION( anyTag, ConditionTagParams, &ResolvedAppearanceInternal::readAnyTag );
    SW_CONDITION( occupied, ConditionNameParams, &ResolvedAppearanceInternal::readOccupied );

    const ResolvedPart* ResolvedAppearance::findPart( const hashed_string& owner, const hashed_string& partName ) const
    {
        return VectorUtil::findIf( _listPart, [&]( const ResolvedPart& part )
        { return part._owner == owner && part._partName == partName; } );
    }

    bool ResolvedAppearance::hasOwner( const hashed_string& owner ) const
    {
        return VectorUtil::containsBy<&ResolvedPart::_owner>( _listPart, owner );
    }

    bool ResolvedAppearance::isRegionHidden( const hashed_string& region ) const
    {
        return VectorUtil::contains( _listHiddenRegion, region );
    }

    const ResolvedAppearance::Morph* ResolvedAppearance::findMorph( const hashed_string& owner, const hashed_string& name ) const
    {
        return VectorUtil::findIf( _listMorph, [&]( const Morph& morph )
        { return morph._owner == owner && morph._name == name; } );
    }

    hashed_string ResolvedAppearance::findSlotItem( const hashed_string& slot ) const
    {
        const AppearanceSlotItem* pFound = VectorUtil::findIf( _listSlotItem, [&]( const AppearanceSlotItem& item )
        { return item._slot == slot; } );
        return pFound != nullptr ? pFound->_itemID : hashed_string{};
    }

    hashed_string ResolvedAppearance::findHidingRule( const hashed_string& owner, const hashed_string& partName ) const
    {
        for ( const HiddenPart& hide : _listHiddenByRule )
        {
            const bool bWholeOwner = hide._owner == owner && hide._part.empty();
            const bool bThisPart   = hide._owner == owner && hide._part == partName;
            if ( bWholeOwner || bThisPart )
                return hide._rule;
        }
        return hashed_string{};
    }

    uint32 ResolvedAppearance::countTrace( const hashed_string& source ) const
    {
        return static_cast<uint32>( VectorUtil::countBy<&TraceEntry::_source>( _listTrace, source ) );
    }

    float32 ResolvedAppearance::snapDamage( float32 damage )
    {
        return unorm8::fromFloat( damage ).toFloat();
    }

    void ResolvedAppearance::resolve( const AppearanceDatabase& database, const ExpandedAppearance& spec, ResolvedAppearance& outResolved )
    {
        using Internal           = ResolvedAppearanceInternal;
        outResolved              = ResolvedAppearance{};
        outResolved._presetID    = spec._presetID;
        outResolved._bodyType    = spec._bodyType;
        outResolved._bodyShape   = spec._bodyShape;
        outResolved._face        = spec._face;
        outResolved._bodyProfile = spec._bodyProfile;

        // 단계 순서가 결과다. 뒤 단계는 앞 단계가 숨긴 항목을 보지 않는다.
        vector<Internal::Entry> listEntry;
        Internal::addBodyEntries( database, spec, listEntry, outResolved );
        Internal::addSlotEntries( database, spec, listEntry, outResolved );
        Internal::applyOccupancy( database, listEntry, outResolved );
        Internal::applySetCompletion( database, spec, listEntry, outResolved );
        vector<Internal::Decision> listDecision;
        Internal::applyRules( database, spec, listEntry, listDecision, outResolved );

        // 출력은 몸, 꾸미기 외형, 슬롯 순서다.
        for ( size_t index = 0; index < listEntry.size(); ++index )
        {
            if ( listEntry[index]._bHidden == SW_TRUE )
                continue;
            Internal::emitEntry( database, listEntry[index], listEntry, static_cast<int32>( index ), listDecision, outResolved );
        }
        Internal::emitDecisions( spec, listDecision, outResolved );
        Internal::applyBodyChannels( database, spec, listEntry, outResolved );
        Internal::applyChannelMaterials( listEntry, outResolved );
        Internal::collectMotions( listEntry, outResolved );
        Internal::emitSkinLayers( database, spec, outResolved );
        (void)VectorUtil::removeRepeated<unordered_set<hashed_string>>( outResolved._listHiddenRegion );
        outResolved._meshHash = computeMeshHash( outResolved );
        outResolved._hash     = computeHash( outResolved, outResolved._meshHash );
    }

    uint64 ResolvedAppearance::computeMeshHash( const ResolvedAppearance& resolved )
    {
        Hasher hasher;
        hasher.add( resolved._bodyType ).add( resolved._bodyShape ).add( resolved._face );
        for ( const ResolvedPart& part : resolved._listPart )
        {
            if ( part.isSkinnedFollower() == false )
                continue; // 휘지 않는 조각 · 프리팹 · 스프라이트는 병합 · 베이크 메시에 들지 않는다
            hasher.add( part._owner ).add( part._partName ).add( part._asset ).add( part._material ).add( part._skeleton );
            hasher.add( part._fit ).add( part._fitTables ).add( part._bodyShapes ).add( part._bDeforms );
            // LOD 규칙은 합친 메시의 낮은 단계를 바꾼다 — 같은 차림을 나누는 캐시 키(`AppearanceBakedMeshCache`)에 든다.
            hasher.add( part._lodDetail ).add( part._lodDropLevel );
            ResolvedAppearanceInternal::addSections( hasher, part ); // 구간 머티리얼(변형 · 규칙 반영)은 병합 메시의 구간이 된다 — 병합 캐시 키가 이 해시다
        }
        for ( const Morph& morph : resolved._listMorph )
        {
            hasher.add( morph._owner ).add( morph._name ).add( morph._weight );
        }
        // 머티리얼 값(염색 · 스칼라)은 넣지 않는다 — 메시가 아니라 부품마다의 머티리얼 인스턴스에 걸린다(`CharacterAppearanceComponent::applyMaterialValues`). 넣었더니 색마다
        // 같은 메시를 다시 굽고 합쳤다(구운 메시 캐시 키가 이 해시다 — 언리얼 Mutable 도 파라미터만 바뀌면 메시를 다시 만들지 않는다). 해석 해시(`computeHash`)에는 든다.
        for ( const ResolvedBoneProportion& proportion : resolved._listBoneProportion )
        {
            hasher.add( proportion._owner ).add( proportion._name ).add( proportion._value );
        }
        for ( const hashed_string& region : resolved._listHiddenRegion )
        {
            hasher.add( region );
        }
        return hasher.finish();
    }

    uint64 ResolvedAppearance::computeHash( const ResolvedAppearance& resolved, uint64 meshHash )
    {
        using Internal = ResolvedAppearanceInternal;
        Hasher hasher;
        hasher.add( meshHash );
        for ( const MaterialValue& value : resolved._listMaterialValue )
        {
            hasher.add( value._owner ).add( value._part ).add( value._section ).add( value._name ).add( value._value ).add( value._channel ).add( value._target ).add( value._shape );
        }
        hasher.add( resolved._presetID ).add( resolved._bodyProfile );
        for ( const ResolvedSkinLayer& layer : resolved._listSkinLayer ) // 굽기 텍스처가 바뀌는 값(메시 해시에는 넣지 않는다 — 병합 메시는 그대로다)
        {
            const SkinLayerValue& value = layer._value;
            hasher.add( value._layer ).add( value._color.toEncoded() ).add( value._opacity ).add( value._offset ).add( value._scale ).add( value._rotation.radians() ).add( value._bMirror );
        }
        for ( const AppearanceSlotItem& item : resolved._listSlotItem )
        {
            hasher.add( item._slot ).add( item._itemID );
        }
        for ( const ResolvedPart& part : resolved._listPart )
        {
            hasher.add( part._owner ).add( part._itemID ).add( part._visualID ).add( part._partName ).add( part._variant ).add( part._materialVariant ).add( part._asset );
            hasher.add( part._material ).add( part._skeleton ).add( part._socketSet ).add( part._rig ).add( part._state ).add( part._damageStage );
            hasher.add( part._layer ).add( part._type ).add( part._bDeforms ).add( part._renderFlags.has_value() );
            const PrimitiveRenderFlags flags = part._renderFlags.value_or( PrimitiveRenderFlags{} );
            hasher.add( flags._bCastShadow ).add( flags._bRenderInMainPass ).add( flags._bRenderInCapture ).add( flags._renderLayerMask ).add( flags._lightingChannels );
            Internal::addPlacement( hasher, part._placement );
            Internal::addSections( hasher, part ); // 휘지 않는 부품의 구간 머티리얼은 메시 해시에 없다
        }
        for ( const Attachment& attachment : resolved._listAttachment )
        {
            hasher.add( attachment._owner ).add( attachment._parameter ).add( attachment._option ).add( attachment._asset );
            Internal::addPlacement( hasher, attachment._placement );
        }
        for ( const SocketSource& source : resolved._listSocketSource )
        {
            hasher.add( source._owner ).add( source._partName ).add( source._socketSet );
        }
        for ( const AppearanceSocketOverride& socketOverride : resolved._listSocketOverride )
        {
            hasher.add( socketOverride._name );
            Internal::addPlacement( hasher, socketOverride._placement );
        }
        for ( const ResolvedDetachedPart& detached : resolved._listDetachedPart )
        {
            hasher.add( detached._owner ).add( detached._itemID ).add( detached._partName ).add( detached._asset );
            Internal::addPlacement( hasher, detached._placement );
            hasher.add( detached._impulse ).add( detached._bFromDamageStage ).add( detached._breakMode ).add( detached._severRegion ).add( detached._breakStrain );
        }
        for ( const EquipmentMotion& motion : resolved._listMotion )
        {
            hasher.add( motion._slot ).add( motion._itemID ).add( motion._motionSet ).add( motion._equipMontage );
        }
        return hasher.finish();
    }
} // namespace sw

#include "ResolvedAppearance.cpp.gen.inl"
