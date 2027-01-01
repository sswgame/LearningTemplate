#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/ItemVisualCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Animation/AnimationSet.h"
#include "Engine/Animation/Rig/RigAsset.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Rendering/Visual/2D/Sprite/SpriteClipAsset.h"
#include "Engine/World/Character/Fit/BodyShapeSet.h"
#include "Engine/World/Character/Fit/FitPartDef.h"
#include "Engine/World/Character/Fit/FitTables.h"
#include "Engine/World/Character/Socket/SocketSet.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearancePartDef.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `<Material name value part section>` 의 칸입니다. 값의 성분은 1~4 개다(`AppearanceMaterialValueDef::makeValue`). */
    REFLECT()
    struct AppearanceMaterialValueParams : public AppearanceMaterialValueDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "value" )
        vector<float32> _listValue{};
    };

    /** @brief `<HideRegion name>` 의 칸입니다. */
    REFLECT()
    struct AppearanceHideRegionParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
    };

    /** @brief `<HidePart part>` 의 칸입니다. */
    REFLECT()
    struct AppearanceHidePartParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _part{};
    };

    namespace
    {
        struct ItemVisualCatalogInternal
        {
            /**
             * @brief 에셋 칸마다 @p function( 칸, 그 칸을 쓰는 부품 종류 ) 를 부릅니다. 종류와 에셋 칸의 짝은 여기 한 곳이다(몸 수정은 에셋이 없다).
             * @details 속성 이름은 칸에서 나온다(`XMLFields::getFieldAttributeName`). 칸을 개명해도 판정과 오류 글이 따라온다.
             */
            template <typename TDef, typename TFunction>
            static void forEachAssetField( const TDef& def, TFunction&& function )
            {
                function( def._meshAsset, AppearancePartType::Skinned );
                function( def._prefabAsset, AppearancePartType::SocketPrefab );
                function( def._spriteAsset, AppearancePartType::Sprite );
            }

            /** @brief 종류 @p type 가 쓰는 에셋 칸의 값입니다. 몸 수정은 비어 있다. */
            template <typename TDef>
            static hashed_string pickAsset( AppearancePartType type, const TDef& def )
            {
                hashed_string asset;
                forEachAssetField( def, [&]( const auto& field, AppearancePartType owner )
                {
                    if ( owner == type )
                        asset = field.getKey();
                } );
                return asset;
            }

            /** @brief 종류 @p type 가 쓰는 에셋 칸의 속성 이름입니다. 몸 수정은 빈 글이다. */
            template <typename TDef>
            static string getAssetAttributeName( AppearancePartType type, const TDef& def )
            {
                string name;
                forEachAssetField( def, [&]( const auto& field, AppearancePartType owner )
                {
                    if ( owner == type )
                        name = XMLFields::getFieldAttributeName( def, field );
                } );
                return name;
            }

            /** @brief 종류에 맞지 않는 에셋 속성이 있으면 오류로 처리합니다. @p def 는 @p node 를 읽은 칸 구조체다. */
            template <typename TDef>
            static void reportMisplacedAssetAttributes( const XMLNode& node, const TDef& def, AppearancePartType type, ValidationContext& context, const XMLSourceText& source, const hashed_string& visualID )
            {
                forEachAssetField( def, [&]( const auto& field, AppearancePartType owner )
                {
                    if ( owner != type && field.empty() == false )
                    {
                        context.addError( "Appearance.PartAttributeNotAllowed", "%#: visual '%#' <%#> of type %# cannot have '%#'", source._path, visualID.c_str(), node.getName(), EnumNameCache::getEnumName( type ),
                                          XMLFields::getFieldAttributeName( def, field ).c_str() );
                    }
                } );
            }

            static bool hasPart( const ItemVisualDef& visual, const hashed_string& part, ValidationContext& context, const XMLSourceText& source, const utf8* pWhere )
            {
                if ( visual.findPart( part ) != nullptr )
                    return true;
                context.addError( "Appearance.PartUnknown", "%#: visual '%#' %# names unknown part '%#'", source._path, visual._id.c_str(), pWhere, part.c_str() );
                return false;
            }

            /** @brief 머티리얼 값 원소(`<Material name value part section>`) 하나를 읽습니다. */
            static AppearanceMaterialValueDef readMaterialValue( const XMLNode& node, ValidationContext& context, const XMLSourceText& source )
            {
                auto [params, bRead]             = GameDataXML::readDef<AppearanceMaterialValueParams>( node, source, context );
                AppearanceMaterialValueDef value = static_cast<const AppearanceMaterialValueDef&>( params );
                const optional<float4>     bound = AppearanceMaterialValueDef::makeValue( params._listValue );
                if ( bound.has_value() )
                    value._value = *bound;
                else if ( bRead ) // 빠졌거나 숫자가 아닌 값은 위 읽기가 보고서에 남겼다
                    source.addError( context, "Appearance.MaterialValueShape", node, "<Material value> needs one to four numbers" );
                return value;
            }

            /** @brief 구간 원소(`<Section name material>`)를 @p inoutListSection 에 더합니다. 같은 이름이 이미 있으면 오류입니다. */
            static void readSection( const XMLNode& node, vector<AppearanceSectionDef>& inoutListSection, ValidationContext& context, const XMLSourceText& source, const hashed_string& visualID,
                                     const hashed_string& partName )
            {
                auto [section, bSectionRead] = GameDataXML::readDef<AppearanceSectionDef>( node, source, context );
                if ( bSectionRead == false )
                    return; // 빠진 이름 · 머티리얼은 위 읽기가 보고서에 남겼다
                const bool bMixedWholeMesh = inoutListSection.empty() == false && ( section._name.empty() || inoutListSection.front()._name.empty() );
                if ( bMixedWholeMesh || VectorUtil::containsBy<&AppearanceSectionDef::_name>( inoutListSection, section._name ) )
                {
                    context.addError( "Appearance.SectionInvalid", "%#: visual '%#' part '%#' has a duplicate section '%#' (a section without a name is the whole mesh and must be alone)", source._path, visualID.c_str(),
                                      partName.c_str(), section._name.c_str() );
                }
                else
                {
                    inoutListSection.push_back( section );
                }
            }

            /** @brief 변형 하나의 자식을 읽는 쪽입니다(표 `XMLElementReadResult::readChildren`). 오류는 문맥에 남아 로드가 지므로 줄은 늘 true 다. */
            struct VariantReader
            {
                const AppearancePartDef&  _part;
                AppearancePartVariantDef& _variant;
                const XMLSourceText&      _source;
                const hashed_string&      _visualID;

                bool readSection( const XMLNode& node, ValidationContext& context )
                {
                    ItemVisualCatalogInternal::readSection( node, _variant._listSection, context, _source, _visualID, _part._name );
                    return true;
                }
                bool readMaterial( const XMLNode& node, ValidationContext& context )
                {
                    const AppearanceMaterialValueDef value = readMaterialValue( node, context, _source );
                    if ( value._part.empty() == false )
                    {
                        context.addError( "Appearance.VariantMaterialPart", "%#: visual '%#' part '%#' variant '%#' <Material> cannot name a part - it applies to its own part", _source._path,
                                          _visualID.c_str(), _part._name.c_str(), _variant._name.c_str() );
                    }
                    else
                    {
                        _variant._listMaterialValue.push_back( value );
                    }
                    return true;
                }
            };

            /** @brief 변형의 자식(`<Section>` 구간 머티리얼, `<Material>` 머티리얼 값)을 읽습니다. 구간 이름이 부품에 있는지는 부품을 다 읽은 뒤 `reportUnknownSections` 가 본다. */
            static void readVariantChildren( const XMLNode& node, const AppearancePartDef& part, AppearancePartVariantDef& inoutVariant, ValidationContext& context, const XMLSourceText& source,
                                             const hashed_string& visualID )
            {
                // 구간은 스킨드 부품만 가진다. 다른 종류의 `<Section>` 은 모르는 원소다.
                using Element                                 = XMLCatalogElement<VariantReader>;
                static constexpr Element kArrSkinnedElement[] = {
                    Element::of<&VariantReader::readSection>( "Section" ),
                    Element::of<&VariantReader::readMaterial>( "Material" ),
                };
                static constexpr Element kArrElement[] = {
                    Element::of<&VariantReader::readMaterial>( "Material" ),
                };
                VariantReader reader{ part, inoutVariant, source, visualID };
                if ( part._type == AppearancePartType::Skinned )
                    XMLElementReadResult::readChildren( reader, node, context, kArrSkinnedElement, source ).relayTo( context );
                else
                    XMLElementReadResult::readChildren( reader, node, context, kArrElement, source ).relayTo( context );
            }

            /** @brief 변형 @p variant 가 적은 구간 이름(`<Section>` · `<Material section>`)이 부품 @p part 의 구간인지 봅니다. 없는 구간이면 오류입니다(조용히 아무것도 바꾸지 않게). */
            static void reportUnknownVariantSections( const AppearancePartDef& part, const AppearancePartVariantDef& variant, ValidationContext& context, const XMLSourceText& source, const hashed_string& visualID )
            {
                for ( const AppearanceSectionDef& section : variant._listSection )
                {
                    if ( part.findSection( section._name ) == nullptr )
                    {
                        context.addError( "Appearance.SectionUnknown", "%#: visual '%#' part '%#' variant '%#' names section '%#' the part does not list", source._path, visualID.c_str(), part._name.c_str(),
                                          variant._name.c_str(), section._name.c_str() );
                    }
                }
                for ( const AppearanceMaterialValueDef& value : variant._listMaterialValue )
                {
                    if ( value._section.empty() == false && part.findSection( value._section ) == nullptr )
                    {
                        context.addError( "Appearance.SectionUnknown", "%#: visual '%#' part '%#' variant '%#' <Material> names section '%#' the part does not list", source._path, visualID.c_str(),
                                          part._name.c_str(), variant._name.c_str(), value._section.c_str() );
                    }
                }
            }

            /** @brief 부품 하나의 자식을 읽는 쪽입니다. 어떤 자식을 받는지는 부품 종류의 표가 정한다(`readPartChildren`). */
            struct PartReader
            {
                AppearancePartDef&   _part;
                const XMLSourceText& _source;
                const hashed_string& _visualID;

                bool readVariant( const XMLNode& node, ValidationContext& context )
                {
                    AppearancePartVariantDef variant = GameDataXML::readDef<AppearancePartVariantDef>( node, _source, context, &XMLFields::isChildReadByCaller )._value; // 에셋 칸 중 무엇을 쓰는지는 부품 종류가 정한다(`pickAsset`)
                    reportMisplacedAssetAttributes( node, variant, _part._type, context, _source, _visualID );
                    readVariantChildren( node, _part, variant, context, _source, _visualID );
                    variant._asset = pickAsset( _part._type, variant );
                    if ( variant._skeleton.empty() == false && _part._type != AppearancePartType::Skinned )
                        context.addError( "Appearance.VariantSkeletonNotSkinned", "%#: visual '%#' part '%#' variant '%#' names a skeleton but the part is not Skinned", _source._path, _visualID.c_str(), _part._name.c_str(), variant._name.c_str() );
                    if ( variant._name.empty() || _part.findVariant( variant._name ) != nullptr )
                        context.addError( "Appearance.VariantNameInvalid", "%#: visual '%#' part '%#' has a variant without a name or a duplicate '%#'", _source._path, _visualID.c_str(), _part._name.c_str(), variant._name.c_str() );
                    else
                        _part._listVariant.push_back( variant );
                    return true;
                }
                bool readMaterialVariant( const XMLNode& node, ValidationContext& context )
                {
                    AppearancePartVariantDef variant = GameDataXML::readDef<AppearancePartVariantDef>( node, _source, context, &XMLFields::isChildReadByCaller )._value;
                    readVariantChildren( node, _part, variant, context, _source, _visualID );
                    // 에셋 칸은 메시 변형(`<Variant>`)의 것이다 — 머티리얼 변형이 적으면 읽히고 쓰이지 않으므로 오류다.
                    bool bHasAsset = false;
                    ItemVisualCatalogInternal::forEachAssetField( variant, [&bHasAsset]( const auto& field, AppearancePartType )
                    { bHasAsset = bHasAsset || field.empty() == false; } );
                    if ( bHasAsset )
                    {
                        context.addError( "Appearance.MaterialVariantAsset", "%#: visual '%#' part '%#' material variant '%#' cannot name an asset (mesh · prefab · sprite)", _source._path, _visualID.c_str(),
                                          _part._name.c_str(), variant._name.c_str() );
                    }
                    // 머티리얼 변형은 머티리얼 · 구간 머티리얼 · 머티리얼 값 가운데 하나는 바꿔야 한다(아무것도 바꾸지 않는 변형은 철자 실수다).
                    const bool bChangesNothing = variant._material.empty() && variant._listSection.empty() && variant._listMaterialValue.empty();
                    const bool bInvalidVariant = variant._name.empty() || bChangesNothing || variant._skeleton.empty() == false || _part.findMaterialVariant( variant._name ) != nullptr;
                    if ( bInvalidVariant )
                        context.addError( "Appearance.VariantNameInvalid", "%#: visual '%#' part '%#' has a bad or duplicate material variant '%#'", _source._path, _visualID.c_str(), _part._name.c_str(), variant._name.c_str() );
                    else
                        _part._listMaterialVariant.push_back( variant );
                    return true;
                }
                bool readSection( const XMLNode& node, ValidationContext& context )
                {
                    ItemVisualCatalogInternal::readSection( node, _part._listSection, context, _source, _visualID, _part._name );
                    return true;
                }
                bool readMorph( const XMLNode& node, ValidationContext& context )
                {
                    _part._listMorph.push_back( GameDataXML::readDef<AppearanceMorphDef>( node, _source, context )._value );
                    return true;
                }
                bool readMaterial( const XMLNode& node, ValidationContext& context )
                {
                    _part._listMaterialValue.push_back( readMaterialValue( node, context, _source ) );
                    return true;
                }
                bool readChannelMaterial( const XMLNode& node, ValidationContext& context )
                {
                    auto [channelMaterial, bChannelMaterialRead] = GameDataXML::readDef<AppearanceChannelMaterialDef>( node, _source, context );
                    if ( bChannelMaterialRead == false )
                        return true; // 빠진 칸은 위 읽기가 보고서에 남겼다
                    if ( channelMaterial._channelMax <= channelMaterial._channelMin )
                    {
                        context.addError( "Appearance.ChannelMaterialRange", "%#: visual '%#' part '%#' <ChannelMaterial channel='%#'> needs channelMax > channelMin", _source._path, _visualID.c_str(),
                                          _part._name.c_str(), channelMaterial._channel.c_str() );
                    }
                    else
                    {
                        _part._listChannelMaterial.push_back( channelMaterial );
                    }
                    return true;
                }
                bool readRender( const XMLNode& node, ValidationContext& context )
                {
                    if ( _part._renderFlags.has_value() )
                        context.addError( "Appearance.PartRenderDuplicate", "%#: visual '%#' part '%#' has more than one <Render>", _source._path, _visualID.c_str(), _part._name.c_str() );
                    _part._renderFlags = GameDataXML::readDef<PrimitiveRenderFlags>( node, _source, context )._value;
                    return true;
                }
                bool readHideRegion( const XMLNode& node, ValidationContext& context )
                {
                    const AppearanceHideRegionParams params = GameDataXML::readDef<AppearanceHideRegionParams>( node, _source, context )._value;
                    if ( params._name.empty() == false )
                        _part._listHiddenRegion.push_back( params._name ); // 이름 없는 구역은 보고서에 오류로 남았다
                    return true;
                }
            };

            /** @brief 부품 @p node 의 자식을 읽습니다. 몸 수정은 모프 · 머티리얼 값 · 숨김 구역만, 다른 종류는 변형 · 채널 머티리얼 · 렌더 깃발(스킨드는 구간도)만 받는다. */
            static void readPartChildren( const XMLNode& node, AppearancePartDef& inoutPart, ValidationContext& context, const XMLSourceText& source, const hashed_string& visualID )
            {
                using Element                                      = XMLCatalogElement<PartReader>;
                static constexpr Element kArrModificationElement[] = {
                    Element::of<&PartReader::readMorph>( "Morph" ),
                    Element::of<&PartReader::readMaterial>( "Material" ),
                    Element::of<&PartReader::readHideRegion>( "HideRegion" ),
                };
                static constexpr Element kArrSkinnedElement[] = {
                    Element::of<&PartReader::readVariant>( "Variant" ),
                    Element::of<&PartReader::readMaterialVariant>( "MaterialVariant" ),
                    Element::of<&PartReader::readSection>( "Section" ),
                    Element::of<&PartReader::readChannelMaterial>( "ChannelMaterial" ),
                    Element::of<&PartReader::readRender>( "Render" ),
                };
                static constexpr Element kArrElement[] = {
                    Element::of<&PartReader::readVariant>( "Variant" ),
                    Element::of<&PartReader::readMaterialVariant>( "MaterialVariant" ),
                    Element::of<&PartReader::readChannelMaterial>( "ChannelMaterial" ),
                    Element::of<&PartReader::readRender>( "Render" ),
                };
                PartReader reader{ inoutPart, source, visualID };
                if ( inoutPart._type == AppearancePartType::BodyModification )
                    XMLElementReadResult::readChildren( reader, node, context, kArrModificationElement, source ).relayTo( context );
                else if ( inoutPart._type == AppearancePartType::Skinned )
                    XMLElementReadResult::readChildren( reader, node, context, kArrSkinnedElement, source ).relayTo( context );
                else
                    XMLElementReadResult::readChildren( reader, node, context, kArrElement, source ).relayTo( context );
            }

            /** @brief 상태 하나의 자식(`<Place>` · `<HidePart>`)을 읽는 쪽입니다. 부품은 먼저 다 읽었다(`readVisual`). */
            struct StateReader
            {
                const ItemVisualDef& _visual;
                AppearanceStateDef&  _state;
                const XMLSourceText& _source;

                bool readPlace( const XMLNode& node, ValidationContext& context )
                {
                    const AppearanceStatePlacementDef placement = GameDataXML::readDef<AppearanceStatePlacementDef>( node, _source, context )._value; // 오류는 보고서에 쌓인다
                    if ( hasPart( _visual, placement._part, context, _source, "<Place>" ) )
                        _state._listPlacement.push_back( placement );
                    return true;
                }
                bool readHidePart( const XMLNode& node, ValidationContext& context )
                {
                    const AppearanceHidePartParams params = GameDataXML::readDef<AppearanceHidePartParams>( node, _source, context )._value;
                    if ( hasPart( _visual, params._part, context, _source, "<HidePart>" ) )
                        _state._listHiddenPart.push_back( params._part );
                    return true;
                }
            };

            /** @brief 피해 단계 하나의 자식(`<Variant>` · `<Material>`)을 읽는 쪽입니다. */
            struct DamageStageReader
            {
                const ItemVisualDef&      _visual;
                AppearanceDamageLevelDef& _stage;
                const XMLSourceText&      _source;

                bool readVariant( const XMLNode& node, ValidationContext& context )
                {
                    const AppearanceStageVariantDef entry = GameDataXML::readDef<AppearanceStageVariantDef>( node, _source, context )._value;
                    const AppearancePartDef*        pPart = _visual.findPart( entry._part );
                    if ( pPart == nullptr || pPart->findVariant( entry._variant ) == nullptr )
                    {
                        context.addError( "Appearance.PartUnknown", "%#: visual '%#' damage stage '%#' names unknown part/variant '%#'/'%#'", _source._path, _visual._id.c_str(), _stage._name.c_str(), entry._part.c_str(),
                                          entry._variant.c_str() );
                    }
                    else
                    {
                        _stage._listVariant.push_back( entry );
                    }
                    return true;
                }
                bool readMaterial( const XMLNode& node, ValidationContext& context )
                {
                    const AppearanceMaterialValueDef value = readMaterialValue( node, context, _source );
                    if ( value._part.empty() == false && hasPart( _visual, value._part, context, _source, "damage <Material>" ) == false )
                        return true;
                    // 구간은 부품 안의 이름이라 부품을 함께 적는다(어느 부품의 구간인지 모르면 조용히 빗나간다).
                    const AppearancePartDef* pPart           = value._part.empty() ? nullptr : _visual.findPart( value._part );
                    const bool               bSectionMissing = pPart == nullptr || pPart->findSection( value._section ) == nullptr;
                    if ( value._section.empty() == false && bSectionMissing )
                    {
                        context.addError( "Appearance.SectionUnknown", "%#: visual '%#' damage stage '%#' <Material> names section '%#' without a part that lists it", _source._path, _visual._id.c_str(),
                                          _stage._name.c_str(), value._section.c_str() );
                        return true;
                    }
                    _stage._listMaterialValue.push_back( value );
                    return true;
                }
            };

            /** @brief 외형 하나의 자식(부품 · 상태 · 몸 채널 · 피해 단계 · 체형별 외형)을 읽는 쪽입니다. 오류는 문맥에 남아 로드가 지므로 줄은 늘 true 다. */
            struct VisualReader
            {
                ItemVisualDef&       _visual;
                const XMLSourceText& _source;

                bool readPart( const XMLNode& node, ValidationContext& context )
                {
                    // 에셋은 종류가 속성을 정한다.
                    auto [part, bPartRead] = GameDataXML::readDef<AppearancePartDef>( node, _source, context, &XMLFields::isChildReadByCaller );
                    if ( bPartRead == false )
                        return true;
                    if ( part._name.empty() || _visual.findPart( part._name ) != nullptr )
                    {
                        context.addError( "Appearance.PartNameInvalid", "%#: visual '%#' has a part without a name or a duplicate '%#'", _source._path, _visual._id.c_str(), part._name.c_str() );
                        return true;
                    }
                    reportMisplacedAssetAttributes( node, part, part._type, context, _source, _visual._id );
                    part._asset = pickAsset( part._type, part );
                    // 자기 리그는 자기 뼈를 움직인다 — 스킨드 부품이고 몸과 다른 자기 스켈레톤을 적어야 한다(몸 스켈레톤을 빌리면 몸 리더 포즈와 다툰다).
                    const bool bRigWithoutOwnSkeleton = part._rig.empty() == false && ( part._type != AppearancePartType::Skinned || part._skeleton.empty() );
                    if ( bRigWithoutOwnSkeleton )
                        context.addError( "Appearance.PartRigNeedsSkeleton", "%#: visual '%#' part '%#' has a 'rig' but is not a Skinned part with its own 'skeleton'", _source._path, _visual._id.c_str(), part._name.c_str() );
                    const bool bFitOnRigidPart = ( part._fit.empty() == false || part._fitTables.empty() == false ) && part._type != AppearancePartType::Skinned;
                    if ( bFitOnRigidPart )
                    {
                        context.addError( "Appearance.PartFitNotAllowed", "%#: visual '%#' part '%#' of type %# cannot have 'fit' or 'fitTables' (only Skinned parts are fitted)", _source._path, _visual._id.c_str(),
                                          part._name.c_str(), EnumNameCache::getEnumName( part._type ) );
                    }
                    if ( part._bodyShapes.empty() == false && part._type != AppearancePartType::Skinned )
                    {
                        context.addError( "Appearance.PartFitNotAllowed", "%#: visual '%#' part '%#' of type %# cannot have 'bodyShapes' (only the Skinned body has body shape axes)", _source._path, _visual._id.c_str(),
                                          part._name.c_str(), EnumNameCache::getEnumName( part._type ) );
                    }
                    // 휘는 것은 스킨드 메시뿐이다(2D 스프라이트 스키닝 · 프리팹 변형은 없다). 휘지 않는 스킨드는 소켓(본 이름 포함) 하나를 따르는 단단한 조각이라
                    // 몸 스켈레톤으로 피팅 · 리그하지 않는다 — 언리얼 소켓에 붙인 Static Mesh, 유니티 본 아래 둔 MeshRenderer 의 자리.
                    if ( part.canDeform() && part._type != AppearancePartType::Skinned )
                    {
                        context.addError( "Appearance.PartDeformsInvalid", "%#: visual '%#' part '%#' of type %# cannot deform - only Skinned parts skin", _source._path, _visual._id.c_str(), part._name.c_str(),
                                          EnumNameCache::getEnumName( part._type ) );
                    }
                    const bool bRigidSkinned = part._type == AppearancePartType::Skinned && part.canDeform() == false;
                    const bool bRigidFitted  = part._rig.empty() == false || part._fit.empty() == false || part._fitTables.empty() == false || part._bodyShapes.empty() == false;
                    if ( bRigidSkinned && bRigidFitted )
                    {
                        context.addError( "Appearance.PartDeformsInvalid", "%#: visual '%#' part '%#' does not deform - it cannot have 'rig', 'fit', 'fitTables' or 'bodyShapes'", _source._path, _visual._id.c_str(),
                                          part._name.c_str() );
                    }
                    // 그리기 순서는 스프라이트만 가진다(3D 메시는 깊이 · 정렬 레이어로 정한다).
                    if ( part._layer != 0 && part._type != AppearancePartType::Sprite )
                    {
                        context.addError( "Appearance.PartAttributeNotAllowed", "%#: visual '%#' part '%#' of type %# cannot have 'layer' (only Sprite parts have a draw order)", _source._path,
                                          _visual._id.c_str(), part._name.c_str(), EnumNameCache::getEnumName( part._type ) );
                    }
                    const string assetAttribute = getAssetAttributeName( part._type, part );
                    if ( assetAttribute.empty() == false && part._asset.empty() )
                        context.addError( "Appearance.PartAssetMissing", "%#: visual '%#' part '%#' needs '%#'", _source._path, _visual._id.c_str(), part._name.c_str(), assetAttribute.c_str() );
                    // 소켓에 붙는 부품(프리팹 · 스프라이트 · 휘지 않는 스킨드 조각)은 붙을 소켓을 적는다.
                    const bool bSocketBound = part._type == AppearancePartType::SocketPrefab || part._type == AppearancePartType::Sprite || bRigidSkinned;
                    if ( bSocketBound && part._listSocket.empty() )
                        context.addError( "Appearance.PartSocketMissing", "%#: visual '%#' part '%#' needs a socket", _source._path, _visual._id.c_str(), part._name.c_str() );
                    const AppearanceBreakMode breakMode          = part.getBreakMode();
                    const bool                bSocketOrBreakable = part._listSocket.empty() == false || breakMode != AppearanceBreakMode::None;
                    if ( part._type == AppearancePartType::BodyModification && bSocketOrBreakable )
                        context.addError( "Appearance.PartBodyModificationInvalid", "%#: visual '%#' body modification '%#' cannot have a socket or break off", _source._path, _visual._id.c_str(), part._name.c_str() );
                    // 방식과 어긋나는 칸은 읽히고 쓰이지 않는다 — 망가지지 않는 부품의 단계, 자르지 않는 부품의 영역, 조각낼 프리팹이 없는 부품이다.
                    const bool bStageWithoutMode = breakMode == AppearanceBreakMode::None && part._breakStage.empty() == false;
                    const bool bRegionMismatch   = ( breakMode == AppearanceBreakMode::Sever ) == part._severRegion.empty();
                    const bool bDebrisOffPrefab  = breakMode == AppearanceBreakMode::Debris && part._type != AppearancePartType::SocketPrefab;
                    const bool bBreakModeInvalid = bStageWithoutMode || bRegionMismatch || bDebrisOffPrefab;
                    if ( bBreakModeInvalid )
                    {
                        context.addError( "Appearance.PartBreakModeInvalid", "%#: visual '%#' part '%#': breakMode %# 와 맞지 않는 칸이 있다 - None 은 breakStage 를, Sever 만 severRegion 을(필수) 적고, Debris 는 SocketPrefab 만 쓴다",
                                          _source._path, _visual._id.c_str(), part._name.c_str(), EnumNameCache::getEnumName( breakMode ) );
                    }
                    readPartChildren( node, part, context, _source, _visual._id );
                    const bool bLODRuleOnUnmerged = ( part._lodDetail != 1.0f || part._lodDropLevel != 0 ) && part._type != AppearancePartType::Skinned;
                    if ( bLODRuleOnUnmerged )
                    {
                        context.addError( "Appearance.LODRuleNotAllowed", "%#: visual '%#' part '%#' of type %# cannot have lodDetail / lodDropLevel (only merged Skinned parts)", _source._path, _visual._id.c_str(),
                                          part._name.c_str(), EnumNameCache::getEnumName( part._type ) );
                    }
                    if ( part._listSection.empty() == false && part._material.empty() == false )
                    {
                        context.addError( "Appearance.SectionWithPartMaterial", "%#: visual '%#' part '%#' has both 'material' and <Section> - give each section its material", _source._path,
                                          _visual._id.c_str(), part._name.c_str() );
                    }
                    // 구간은 변형보다 뒤에 적을 수 있다 — 다 읽은 뒤 변형이 짚는 구간을 본다.
                    for ( const AppearancePartVariantDef& variant : part._listVariant )
                    {
                        reportUnknownVariantSections( part, variant, context, _source, _visual._id );
                    }
                    for ( const AppearancePartVariantDef& variant : part._listMaterialVariant )
                    {
                        reportUnknownVariantSections( part, variant, context, _source, _visual._id );
                    }
                    _visual._listPart.push_back( part );
                    return true;
                }

                bool readState( const XMLNode& node, ValidationContext& context )
                {
                    AppearanceStateDef state = GameDataXML::readDef<AppearanceStateDef>( node, _source, context, &XMLFields::isChildReadByCaller )._value;
                    if ( state._name.empty() || _visual.findState( state._name ) != nullptr )
                    {
                        context.addError( "Appearance.StateNameInvalid", "%#: visual '%#' has a state without a name or a duplicate '%#'", _source._path, _visual._id.c_str(), state._name.c_str() );
                        return true;
                    }
                    using Element                          = XMLCatalogElement<StateReader>;
                    static constexpr Element kArrElement[] = {
                        Element::of<&StateReader::readPlace>( "Place" ),
                        Element::of<&StateReader::readHidePart>( "HidePart" ),
                    };
                    StateReader reader{ _visual, state, _source };
                    XMLElementReadResult::readChildren( reader, node, context, kArrElement, _source ).relayTo( context );
                    _visual._listState.push_back( state );
                    return true;
                }

                bool readDamageStage( const XMLNode& node, ValidationContext& context )
                {
                    auto [stage, bStageRead] = GameDataXML::readDef<AppearanceDamageLevelDef>( node, _source, context, &XMLFields::isChildReadByCaller );
                    if ( bStageRead == false )
                        return true;
                    const float32 previous            = _visual._listDamageStage.empty() ? 0.0f : _visual._listDamageStage.back()._threshold;
                    const bool    bOrdered            = previous < stage._threshold && stage._threshold <= 1.0f;
                    const bool    bInvalidDamageStage = stage._name.empty() || _visual.findDamageStage( stage._name ) != nullptr || bOrdered == false;
                    if ( bInvalidDamageStage )
                    {
                        context.addError( "Appearance.DamageStageThreshold", "%#: visual '%#' damage stage '%#' needs a unique name and a threshold in (previous, 1]", _source._path, _visual._id.c_str(), stage._name.c_str() );
                        return true;
                    }
                    using Element                          = XMLCatalogElement<DamageStageReader>;
                    static constexpr Element kArrElement[] = {
                        Element::of<&DamageStageReader::readVariant>( "Variant" ),
                        Element::of<&DamageStageReader::readMaterial>( "Material" ),
                    };
                    DamageStageReader reader{ _visual, stage, _source };
                    XMLElementReadResult::readChildren( reader, node, context, kArrElement, _source ).relayTo( context );
                    _visual._listDamageStage.push_back( stage );
                    return true;
                }

                /** @brief 몸 채널 층(`<BodyChannel name value priority blend/>`)을 읽습니다. 같은 채널을 두 번 적으면 오류입니다(어느 층이 이기는지 모호하다). */
                bool readBodyChannel( const XMLNode& node, ValidationContext& context )
                {
                    auto [layer, bLayerRead] = GameDataXML::readDef<BodyChannelLayerDef>( node, _source, context );
                    if ( bLayerRead )
                        (void)GameDataXML::addUnique<&BodyChannelLayerDef::_name>( layer, node, _source, context, _visual._listBodyChannel, _visual._id.c_str() ); // 겹친 채널은 오류로 남는다
                    return true;
                }

                bool readBodyVariant( const XMLNode& node, ValidationContext& context )
                {
                    const ItemVisualBodyVariant variant = GameDataXML::readDef<ItemVisualBodyVariant>( node, _source, context )._value;
                    if ( variant._listBody.empty() )
                        context.addError( "Appearance.ForBodyShape", "%#: visual '%#' <ForBody> needs bodies", _source._path, _visual._id.c_str() );
                    else if ( variant._visual.empty() == false )
                        _visual._listBodyVariant.push_back( variant );
                    return true;
                }
            };

            static void readVisualChildren( const XMLNode& node, ItemVisualDef& inoutVisual, ValidationContext& context, const XMLSourceText& source )
            {
                // 부품을 먼저 모두 읽는다(표 순서). 상태와 피해 단계가 파일 안의 순서와 상관없이 부품을 가리킬 수 있게 하기 위해서다.
                using Element                          = XMLCatalogElement<VisualReader>;
                static constexpr Element kArrElement[] = {
                    Element::of<&VisualReader::readPart>( "Part" ),
                    Element::of<&VisualReader::readState>( "State" ),
                    Element::of<&VisualReader::readBodyChannel>( "BodyChannel" ),
                    Element::of<&VisualReader::readDamageStage>( "DamageStage" ),
                    Element::of<&VisualReader::readBodyVariant>( "ForBody" ),
                };
                VisualReader reader{ inoutVisual, source };
                XMLElementReadResult::readChildrenInTableOrder( reader, node, context, kArrElement, source ).relayTo( context );
                if ( inoutVisual._defaultState.empty() == false && inoutVisual.findState( inoutVisual._defaultState ) == nullptr )
                    context.addError( "Appearance.DefaultStateUnknown", "%#: visual '%#' default state '%#' is not one of its states", source._path, inoutVisual._id.c_str(), inoutVisual._defaultState.c_str() );
                if ( inoutVisual._defaultState.empty() && inoutVisual._listState.empty() == false )
                    inoutVisual._defaultState = inoutVisual._listState.front()._name;
                for ( const AppearancePartDef& part : inoutVisual._listPart )
                {
                    if ( part._breakStage.empty() == false && inoutVisual.findDamageStage( part._breakStage ) == nullptr )
                        context.addError( "Appearance.DamageStageUnknown", "%#: visual '%#' part '%#' breaks at unknown damage stage '%#'", source._path, inoutVisual._id.c_str(), part._name.c_str(), part._breakStage.c_str() );
                }
            }

            /** @brief `<ItemVisual>` 하나를 읽어 카탈로그에 더합니다. 오류는 문맥에 남아 로드가 지므로 줄은 늘 true 다. */
            static bool readEntry( XMLCatalogEntryReader<ItemVisualDef>& reader, const XMLNode& node, ValidationContext& context )
            {
                ItemVisualDef visual = GameDataXML::readDef<ItemVisualDef>( node, reader._source, context, &XMLFields::isChildReadByCaller )._value; // 오류는 보고서에 쌓인다
                if ( visual._id.empty() )
                    return true; // 빠진 id 는 위 읽기가 보고서에 남겼다
                readVisualChildren( node, visual, context, reader._source );
                (void)GameDataXML::addUnique( visual, node, reader._source, context, reader._catalog ); // 겹친 id 는 더하지 않고 오류로 남는다
                return true;
            }
        };
    } // namespace

    optional<float4> AppearanceMaterialValueDef::makeValue( const vector<float32>& listComponent )
    {
        if ( listComponent.empty() || listComponent.size() > 4 )
            return {};
        const auto component = [&listComponent]( size_t index )
        { return index < listComponent.size() ? listComponent[index] : 0.0f; };
        return float4( component( 0 ), component( 1 ), component( 2 ), component( 3 ) );
    }

    AppearancePartVariantDef::AppearancePartVariantDef() = default;

    AppearancePartDef::AppearancePartDef() = default;

    ItemVisualDef::ItemVisualDef()
        : _bAdultOnly{ SW_FALSE }
    {
    }

    const AppearancePartVariantDef* AppearancePartDef::findVariant( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AppearancePartVariantDef::_name>( _listVariant, name );
    }

    const AppearancePartVariantDef* AppearancePartDef::findMaterialVariant( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AppearancePartVariantDef::_name>( _listMaterialVariant, name );
    }

    const AppearanceSectionDef* AppearancePartDef::findSection( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AppearanceSectionDef::_name>( _listSection, name );
    }

    const AppearancePartDef* ItemVisualDef::findPart( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AppearancePartDef::_name>( _listPart, name );
    }

    bool AppearanceSectionDef::matchesTag( const hashed_string& tag ) const
    {
        return _name == tag || ( _alias.empty() == false && _alias == tag ) || VectorUtil::contains( _listGroup, tag );
    }

    float32 AppearanceChannelMaterialDef::computeValue( float32 channelValue ) const
    {
        const float32 t = MathUtil::saturate( ( channelValue - _channelMin ) / ( _channelMax - _channelMin ) ); // 읽기가 channelMax > channelMin 을 지켰다
        return MathUtil::lerp( _valueMin, _valueMax, t );
    }

    bool ItemVisualDef::hasSectionTag( const hashed_string& tag ) const
    {
        for ( const AppearancePartDef& part : _listPart )
        {
            for ( const AppearanceSectionDef& section : part._listSection )
            {
                if ( section.matchesTag( tag ) )
                    return true;
            }
        }
        return false;
    }

    const AppearanceStateDef* ItemVisualDef::findState( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AppearanceStateDef::_name>( _listState, name );
    }

    const AppearanceDamageLevelDef* ItemVisualDef::findDamageStage( const hashed_string& name ) const
    {
        const optional<int32> index = findDamageStageIndex( name );
        return index.has_value() ? &_listDamageStage[static_cast<size_t>( *index )] : nullptr;
    }

    optional<int32> ItemVisualDef::findDamageStageIndex( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&AppearanceDamageLevelDef::_name, int32>( _listDamageStage, name );
    }

    int32 ItemVisualDef::computeDamageStageIndex( float32 damage ) const
    {
        int32 stageIndex = constant::InvalidIndex::kInt32;
        for ( size_t index = 0; index < _listDamageStage.size(); ++index )
        {
            if ( _listDamageStage[index]._threshold <= damage )
                stageIndex = static_cast<int32>( index );
        }
        return stageIndex;
    }

    bool ItemVisualCatalog::load( const XMLNode& root, ValidationContext& context, const XMLSourceText& source )
    {
        clear();
        const size_t errorCountBefore = context.getIssues().size();
        GameDataXML::reportRootAttributes( root, source, context );
        (void)XMLCatalogEntryReader<ItemVisualDef>::readRoot<&ItemVisualCatalogInternal::readEntry>( _visualCatalog, root, "ItemVisual", context, source );
        return context.getIssues().size() == errorCountBefore;
    }

    const ItemVisualDef* ItemVisualCatalog::findVisualForBody( const hashed_string& id, const hashed_string& bodyVisual ) const
    {
        const ItemVisualDef* pVisual = findVisual( id );
        if ( pVisual == nullptr || bodyVisual.empty() )
            return pVisual;
        for ( const ItemVisualBodyVariant& variant : pVisual->_listBodyVariant )
        {
            if ( VectorUtil::contains( variant._listBody, bodyVisual ) )
                return findVisual( variant._visual ); // 읽기 마무리가 있는 id 인지 봤다
        }
        return pVisual;
    }
} // namespace sw

#include "ItemVisualCatalog.cpp.gen.inl"
