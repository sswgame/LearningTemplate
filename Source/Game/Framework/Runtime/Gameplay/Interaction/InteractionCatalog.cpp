#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionCatalog.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct InteractionCatalogInternal
        {
            // <Interaction> 은 상호작용 칸(InteractionDef)과 첫 단계 칸(InteractionStepDef)을 함께 적는다 — 두 스키마가 서로의 칸을 손 읽기로 넘긴다.
            // 넘길 이름은 상대 스키마의 PROPERTY 에서 얻는다. 손으로 적은 표는 칸 이름이 바뀔 때 따라오지 않았다.
            static bool isFieldOf( const TypeInfo& typeInfo, const utf8* pName )
            {
                for ( const PropertyInfo& prop : typeInfo.getPropertiesWithBase() )
                {
                    if ( XMLNode::isSameName( pName, XMLFields::getAttributeName( prop ).c_str() ) )
                        return true;
                }
                return false;
            }

            static bool isStepField( const utf8* pName ) { return isFieldOf( *InteractionStepDef::StaticType(), pName ) || XMLNode::isSameName( pName, "pairedAnimation" ); }
            static bool isInteractionField( const utf8* pName )
            {
                return isFieldOf( *InteractionDef::StaticType(), pName ) || XMLNode::isSameName( pName, "requiredTags" ) || XMLNode::isSameName( pName, "forbiddenTags" );
            }

            /** @brief 쉼표로 나뉜 태그를 더합니다. 선언되지 않은 태그는 오류(`Interaction.TagUndeclared`)이고 false 입니다. */
            [[nodiscard]] static bool readTags( string_view text, TagContainer& outTags, ValidationContext& context )
            {
                bool bValid = true;
                StringUtil::forEachToken( text, XMLReadUtil::kListSeparators, [&]( string_view token )
                {
                    const optional<TagID> tag = TagRegistry::find( token );
                    if ( tag.has_value() )
                    {
                        outTags.addTag( *tag );
                        return;
                    }
                    context.addError( "Interaction.TagUndeclared", "%#: tag '%#' is not declared in the tag tables (<pack>/data/tags.xml)", context.getSourceLabel(), token );
                    bValid = false;
                } );
                return bValid;
            }

            /** @brief 단계 속성(mode, prompt, montage, durationSeconds, presses, decay, maxParticipants, pairedAnimation, interactorRole, interactableRole)을 읽습니다. 빠진 속성은 @p inoutStep 의 값을 그대로 둡니다. */
            [[nodiscard]] static bool readStep( const XMLNode& node, InteractionStepDef& inoutStep, ValidationContext& context, XMLFields::AcceptAttributeFunction pfnOtherField )
            {
                // 칸은 InteractionStepDef 의 PROPERTY(적지 않은 칸은 @p inoutStep 의 값 그대로). 페어드 애니메이션 경로 목록만 손으로 푼다.
                const bool  bValid           = XMLFields::overlayProperties( node, inoutStep, context, { "pairedAnimation" }, pfnOtherField );
                const utf8* pPairedAnimation = node.findAttribute( "pairedAnimation" );
                if ( pPairedAnimation != nullptr )
                {
                    inoutStep._listPairedAnimationPath.clear();
                    StringUtil::forEachToken( string_view( pPairedAnimation ), "; ", [&inoutStep]( string_view token )
                    { inoutStep._listPairedAnimationPath.push_back( string{ token } ); } );
                }
                return bValid;
            }

            /** @brief 반응 단계의 때 범위는 뒤집히지 않아야 하고, 페어드 애니메이션을 쓰는 단계는 두 역할이 있어야 하고, 몽타주와 함께 쓰지 않습니다(둘 다 하는 쪽의 애니메이터를 재생한다). */
            [[nodiscard]] static bool validateStep( const InteractionStepDef& step, const hashed_string& interactionID, string_view sourceName )
            {
                if ( step._mode == InteractionInputMode::Reaction && step._delayMaxSeconds < step._delayMinSeconds )
                {
                    SW_LOG_WARNING_ID( "InteractionCatalog.ReactionDelayReversed", "%#: <Interaction id=\"%#\"> delayMax %# is below delayMin %#", sourceName, interactionID.c_str(), step._delayMaxSeconds.toSeconds(), step._delayMinSeconds.toSeconds() );
                    return false;
                }
                if ( step._listPairedAnimationPath.empty() )
                    return true;
                bool bValid = true;
                if ( step._interactorRole.empty() || step._interactableRole.empty() )
                {
                    SW_LOG_WARNING_ID( "InteractionCatalog.InteractionIdPairedAnimationNeeds", "%#: <Interaction id=\"%#\"> pairedAnimation needs interactorRole and interactableRole", sourceName, interactionID.c_str() );
                    bValid = false;
                }
                if ( step._montage.empty() == false )
                {
                    SW_LOG_WARNING_ID( "InteractionCatalog.InteractionIdBothMontage", "%#: <Interaction id=\"%#\"> has both montage and pairedAnimation on one step", sourceName, interactionID.c_str() );
                    bValid = false;
                }
                return bValid;
            }

            /** @brief `<Interaction>` 의 `<Step>` 을 읽는 쪽입니다. 단계는 루트에 적은 첫 단계 칸에서 시작한다. */
            struct InteractionReader
            {
                InteractionDef&           _def;
                const InteractionStepDef& _rootStep;

                bool readStepElement( const XMLNode& node, ValidationContext& context )
                {
                    InteractionStepDef step  = _rootStep;
                    const bool         bRead = readStep( node, step, context, nullptr );
                    _def._listStep.push_back( step );
                    return bRead;
                }
            };

            /** @brief `<SmartObject>` 의 `<Slot>` 을 읽는 쪽입니다. 각은 도(±360)로 적는다(PROPERTY 가 본다). */
            struct SmartObjectReader
            {
                SmartObjectDef& _def;

                bool readSlot( const XMLNode& node, ValidationContext& context )
                {
                    auto [slot, bSlotRead] = XMLFields::readProperties<SmartObjectSlotDef>( node, context, { "tags" } );
                    const bool bTagsRead   = readTags( node.getAttributeText( "tags" ), slot._tags, context );
                    _def._listSlot.push_back( slot );
                    return bSlotRead && bTagsRead;
                }
            };
        };

    } // namespace

    /** 진행 중인 세션이 옛 정의를 읽으므로 제자리에서 바꾸지 않고 떼어 낸다. 스키마 테스트와 카탈로그 편집기도 이 정의로 파일을 읽는다. */
    SW_MODULE_SHARED_ASSET_CACHE( Interactions, InteractionCatalog, SW_GAME_API,
                                  InteractionCatalog::kAssetType.withLoader( AssetTypeLoader::of<InteractionCatalog>( MemoryTag::Game ) ) );

} // namespace sw

namespace sw
{
    InteractionDef::InteractionDef()
        : _listStep{}
        , _requiredTags{}
        , _forbiddenTags{}
        , _bLineOfSight{ SW_TRUE }
        , _bEndStartEffect{ SW_TRUE }
    {
    }

    bool InteractionDef::allowsInteractor( const TagContainer& interactorTags ) const
    {
        return interactorTags.matchesTags( _requiredTags, _forbiddenTags );
    }

    PropertyReadResult<InteractionDef> InteractionCatalog::readInteraction( const XMLNode& node, ValidationContext& context ) const
    {
        using Internal = InteractionCatalogInternal;
        // 적지 않은 칸은 InteractionDef 의 초기값이다. 각은 도로 적는다(`Radians`). 범위 밖 값은 자르지 않고 오류다(PROPERTY 가 본다).
        PropertyReadResult<InteractionDef> read = XMLFields::readProperties<InteractionDef>( node, context, { "requiredTags", "forbiddenTags" }, &Internal::isStepField );
        InteractionDef&                    def  = read._value;
        read._bValid                            = Internal::readTags( node.getAttributeText( "requiredTags" ), def._requiredTags, context ) && read._bValid;
        read._bValid                            = Internal::readTags( node.getAttributeText( "forbiddenTags" ), def._forbiddenTags, context ) && read._bValid;

        InteractionStepDef rootStep;
        read._bValid = Internal::readStep( node, rootStep, context, &Internal::isInteractionField ) && read._bValid;

        using Element                          = XMLCatalogElement<Internal::InteractionReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&Internal::InteractionReader::readStepElement>( "Step" ),
        };
        Internal::InteractionReader reader{ def, rootStep };
        read._bValid = XMLElementReadResult::readChildren( reader, node, context, kArrElement, XMLSourceText{} ).isClean() && read._bValid;
        if ( def._listStep.empty() )
            def._listStep.push_back( rootStep );
        for ( const InteractionStepDef& step : def._listStep )
        {
            read._bValid = Internal::validateStep( step, def._id, context.getSourceLabel() ) && read._bValid;
        }
        return read;
    }

    PropertyReadResult<SmartObjectDef> InteractionCatalog::readSmartObject( const XMLNode& node, ValidationContext& context ) const
    {
        using Internal                          = InteractionCatalogInternal;
        PropertyReadResult<SmartObjectDef> read = XMLFields::readProperties<SmartObjectDef>( node, context );
        using Element                           = XMLCatalogElement<Internal::SmartObjectReader>;
        static constexpr Element kArrElement[]  = {
            Element::of<&Internal::SmartObjectReader::readSlot>( "Slot" ),
        };
        Internal::SmartObjectReader reader{ read._value };
        read._bValid = XMLElementReadResult::readChildren( reader, node, context, kArrElement, XMLSourceText{} ).isClean() && read._bValid;
        return read;
    }

    bool InteractionCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<InteractionCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&InteractionCatalog::loadInteraction>( "Interaction" ).uncounted(),
            Element::of<&InteractionCatalog::loadSmartObject>( "SmartObject" ).uncounted(),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement ).isClean();
    }

    bool InteractionCatalog::loadInteraction( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = readInteraction( node, context );
        if ( def._id.empty() )
        {
            context.addWarning( "InteractionCatalog.InteractionWithoutIdSkipped", "<Interaction> without an id - skipped" );
            return false;
        }
        return GameDataXML::isAdded( addInteraction( def ), context ) && bValid;
    }

    bool InteractionCatalog::loadSmartObject( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = readSmartObject( node, context );
        if ( def._id.empty() )
        {
            context.addWarning( "InteractionCatalog.SmartObjectWithoutIdSkipped", "<SmartObject> without an id - skipped" );
            return false;
        }
        return GameDataXML::isAdded( addSmartObject( def ), context ) && bValid;
    }

} // namespace sw
