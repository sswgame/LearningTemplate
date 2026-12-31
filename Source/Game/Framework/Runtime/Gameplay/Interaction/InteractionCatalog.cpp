#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionCatalog.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct InteractionCatalogInternal
        {
            // <Interaction> 은 상호작용 칸(InteractionDef)과 첫 단계 칸(InteractionStepDef)을 함께 적는다 — 두 스키마가 서로의 칸을 넘긴다.
            // 넘길 이름은 상대 스키마의 PROPERTY 에서 얻는다. 손으로 적은 표는 칸 이름이 바뀔 때 따라오지 않았다.
            static bool isStepField( const utf8* pName ) { return XMLFields::isFieldName<InteractionStepDef>( pName ); }
            static bool isInteractionField( const utf8* pName ) { return XMLFields::isFieldName<InteractionDef>( pName ); }

            /** @brief 단계 속성(mode, prompt, montage, duration, presses, decay, maxParticipants, pairedAnimation, interactorRole, interactableRole)을 읽습니다. 빠진 속성은 @p inoutStep 의 값을 그대로 둡니다. */
            [[nodiscard]] static bool readStep( const XMLNode& node, InteractionStepDef& inoutStep, ValidationContext& context, XMLFields::AcceptAttributeFunction pfnOtherField )
            {
                // 칸은 InteractionStepDef 의 PROPERTY(적지 않은 칸은 @p inoutStep 의 값 그대로).
                return XMLFields::overlayProperties( node, inoutStep, context, pfnOtherField );
            }

            /** @brief 반응 단계의 때 범위는 뒤집히지 않아야 하고, 페어드 애니메이션을 쓰는 단계는 두 역할이 있어야 하고, 몽타주와 함께 쓰지 않습니다(둘 다 하는 쪽의 애니메이터를 재생한다). */
            [[nodiscard]] static bool validateStep( const InteractionStepDef& step, const hashed_string& interactionID, ValidationContext& context )
            {
                if ( step._mode == InteractionInputMode::Reaction && step._delayMax < step._delayMin )
                {
                    context.addError( "InteractionCatalog.ReactionDelayReversed", "<Interaction id=\"%#\"> delayMax %# is below delayMin %#", interactionID.c_str(), step._delayMax.toSeconds(),
                                      step._delayMin.toSeconds() );
                    return false;
                }
                if ( step._listPairedAnimationPath.empty() )
                    return true;
                bool bValid = true;
                if ( step._interactorRole.empty() || step._interactableRole.empty() )
                {
                    context.addError( "InteractionCatalog.InteractionIdPairedAnimationNeeds", "<Interaction id=\"%#\"> pairedAnimation needs interactorRole and interactableRole", interactionID.c_str() );
                    bValid = false;
                }
                if ( step._montage.empty() == false )
                {
                    context.addError( "InteractionCatalog.InteractionIdBothMontage", "<Interaction id=\"%#\"> has both montage and pairedAnimation on one step", interactionID.c_str() );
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
        };

    } // namespace

    /** 진행 중인 세션이 옛 정의를 읽으므로 제자리에서 바꾸지 않고 떼어 낸다. 스키마 테스트와 카탈로그 편집기도 이 정의로 파일을 읽는다. */
    SW_MODULE_SHARED_ASSET_CACHE( Interactions, InteractionCatalog, SW_GAME_API,
                                  InteractionCatalog::kAssetType.withLoader( AssetTypeLoader::of<InteractionCatalog>( MemoryTag::Game ) ) );

    InteractionDef::InteractionDef()
        : _listStep{}
        , _bLineOfSight{ SW_TRUE }
        , _bEndStartEffect{ SW_TRUE }
    {
    }

    void InteractionCatalog::collectReferencedAssetPaths( vector<string>& inoutListPath ) const
    {
        for ( const InteractionDef& def : _interactionCatalog.getAll() )
        {
            for ( const InteractionStepDef& step : def._listStep )
            {
                inoutListPath.insert( inoutListPath.end(), step._listPairedAnimationPath.begin(), step._listPairedAnimationPath.end() );
            }
        }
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
        using Internal = InteractionCatalogInternal;
        // 적지 않은 칸은 InteractionDef 의 초기값이다. 각은 도로 적는다(`Radians`). 범위 밖 값은 자르지 않고 오류다(PROPERTY 가 본다).
        auto [def, bValid] = XMLFields::readProperties<InteractionDef>( node, context, &Internal::isStepField );

        InteractionStepDef rootStep;
        bValid = Internal::readStep( node, rootStep, context, &Internal::isInteractionField ) && bValid;

        using Element                          = XMLCatalogElement<Internal::InteractionReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&Internal::InteractionReader::readStepElement>( "Step" ),
        };
        Internal::InteractionReader reader{ def, rootStep };
        bValid = XMLElementReadResult::readChildren( reader, node, context, kArrElement, XMLSourceText{} ).isClean() && bValid;
        if ( def._listStep.empty() )
            def._listStep.push_back( rootStep );
        for ( const InteractionStepDef& step : def._listStep )
        {
            bValid = Internal::validateStep( step, def._id, context ) && bValid;
        }
        if ( def._id.empty() )
        {
            context.addWarning( "InteractionCatalog.InteractionWithoutIdSkipped", "<Interaction> without an id - skipped" );
            return false;
        }
        return GameDataXML::validateAdded( _interactionCatalog.tryAdd( def ), context ) && bValid;
    }

    bool InteractionCatalog::loadSmartObject( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bRead] = XMLFields::readProperties<SmartObjectDef>( node, context );
        if ( def._id.empty() )
        {
            context.addWarning( "InteractionCatalog.SmartObjectWithoutIdSkipped", "<SmartObject> without an id - skipped" );
            return false;
        }
        return GameDataXML::validateAdded( _smartObjectCatalog.tryAdd( def ), context ) && bRead;
    }

} // namespace sw
