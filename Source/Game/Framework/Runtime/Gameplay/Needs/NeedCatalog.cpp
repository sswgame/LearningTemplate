#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Needs/NeedCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    NeedCatalog::NeedCatalog()
        : _listNeed{}
        , _listAction{}
        , _listBodyChannel{}
    {
    }

    float32 NeedBodyChannelDef::computeValue( float32 ratio ) const
    {
        const float32 value = _atZero + ( _atOne - _atZero ) * MathUtil::saturate( ratio );
        return MathUtil::round( value / _step ) * _step;
    }

    void NeedCatalog::clear()
    {
        _listNeed.clear();
        _listAction.clear();
        _listBodyChannel.clear();
    }

    const NeedDef* NeedCatalog::findNeed( const hashed_string& needID ) const
    {
        return VectorUtil::findBy<&NeedDef::_id>( _listNeed, needID );
    }

    const NeedActionDef* NeedCatalog::findAction( const hashed_string& actionID ) const
    {
        return VectorUtil::findBy<&NeedActionDef::_id>( _listAction, actionID );
    }

    const utf8* NeedCatalog::findProblem( const NeedDef& def ) const
    {
        if ( def._id.empty() || findNeed( def._id ) != nullptr )
            return "the need id is empty or used twice";
        const bool bRange = def._max > 0.0f && 0.0f <= def._startRatio && def._startRatio <= 1.0f && def._recoveryDelayUnits >= 0.0f && def._bufferMax >= 0.0f;
        if ( bRange == false )
            return "max must be above 0, startRatio 0..1, recoveryDelayUnits and bufferMax not negative";
        if ( ( 0.0f <= def._exhaustRecover && def._exhaustRecover <= def._max ) == false )
            return "exhaustRecover must be 0..max";
        for ( const NeedLevelDef& stage : def._listStage )
        {
            if ( stage._from > stage._to )
                return "a stage has 'from' above 'to'";
        }
        return nullptr;
    }

    const utf8* NeedCatalog::findProblem( const NeedActionDef& def ) const
    {
        if ( def._id.empty() || findAction( def._id ) != nullptr )
            return "the action id is empty or used twice";
        for ( const NeedChangeDef& change : def._listChange )
        {
            if ( findNeed( change._need ) == nullptr )
                return "a change names a need that is not declared";
        }
        return nullptr;
    }

    bool NeedCatalog::addNeed( const NeedDef& def )
    {
        const utf8* pProblem = findProblem( def );
        if ( pProblem != nullptr )
        {
            SW_LOG_ERROR_ID( "NeedCatalog.RefusedNeed", "욕구 '%#' 를 받지 않는다: %#", def._id.c_str(), pProblem );
            return false;
        }
        _listNeed.push_back( def );
        return true;
    }

    bool NeedCatalog::addAction( const NeedActionDef& def )
    {
        const utf8* pProblem = findProblem( def );
        if ( pProblem != nullptr )
        {
            SW_LOG_ERROR_ID( "NeedCatalog.RefusedAction", "욕구 행동 '%#' 를 받지 않는다: %#", def._id.c_str(), pProblem );
            return false;
        }
        _listAction.push_back( def );
        return true;
    }

    XMLElementReadResult NeedCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<NeedCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&NeedCatalog::loadNeed>( "Need" ),
            Element::of<&NeedCatalog::loadAction>( "Action" ).uncounted(), // 행동은 수치를 가리키므로 수치를 먼저 다 읽는다
            Element::of<&NeedCatalog::loadBodyChannel>( "BodyChannel" ).uncounted(),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInTableOrder( *this, root, context, kArrElement );

        // 뒤에 적은 것을 가리킬 수 있는 참조(Drift · spoiled)는 다 읽은 뒤에 본다.
        for ( const NeedDef& need : _listNeed )
        {
            for ( const NeedLevelDef& stage : need._listStage )
            {
                for ( const NeedDriftDef& drift : stage._listDrift )
                {
                    if ( findNeed( drift._need ) == nullptr )
                        context.addError( "NeedCatalog.UnknownDriftNeed", "stage '%#' of '%#' drifts the undeclared need '%#'", stage._id.c_str(), need._id.c_str(), drift._need.c_str() );
                }
            }
        }
        for ( const NeedActionDef& action : _listAction )
        {
            if ( action._spoiled.empty() == false && findAction( action._spoiled ) == nullptr )
                context.addError( "NeedCatalog.UnknownSpoiledAction", "action '%#' spoils into the undeclared action '%#'", action._id.c_str(), action._spoiled.c_str() );
        }
        return result;
    }

    bool NeedCatalog::loadNeed( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bRead] = XMLFields::readProperties<NeedDef>( node, context );
        if ( bRead == false )
            return false;
        for ( const XMLNode child : node.children() )
        {
            if ( XMLNode::isSameName( child.getName(), "Stress" ) )
            {
                auto [stress, bStressRead] = XMLFields::readProperties<NeedStressDef>( child, context );
                if ( bStressRead == false )
                    return false;
                def._listStress.push_back( stress );
                continue;
            }
            if ( XMLNode::isSameName( child.getName(), "Stage" ) == false )
            {
                context.addError( "NeedCatalog.UnknownElement", "<Need id=\"%#\"> has the unknown element <%#>", def._id.c_str(), child.getName() );
                return false;
            }
            auto [stage, bStageRead] = XMLFields::readProperties<NeedLevelDef>( child, context );
            if ( bStageRead == false )
                return false;
            for ( const XMLNode entry : child.children() )
            {
                if ( XMLNode::isSameName( entry.getName(), "Modifier" ) )
                {
                    auto [modifier, bModifierRead] = XMLFields::readProperties<NeedModifierDef>( entry, context );
                    if ( bModifierRead == false )
                        return false;
                    stage._listModifier.push_back( modifier );
                }
                else if ( XMLNode::isSameName( entry.getName(), "Drift" ) )
                {
                    auto [drift, bDriftRead] = XMLFields::readProperties<NeedDriftDef>( entry, context );
                    if ( bDriftRead == false )
                        return false;
                    stage._listDrift.push_back( drift );
                }
                else
                {
                    context.addError( "NeedCatalog.UnknownElement", "<Stage id=\"%#\"> has the unknown element <%#>", stage._id.c_str(), entry.getName() );
                    return false;
                }
            }
            def._listStage.push_back( std::move( stage ) );
        }
        const utf8* pProblem = findProblem( def );
        if ( pProblem != nullptr )
        {
            context.addError( "NeedCatalog.RefusedNeed", "need '%#': %#", def._id.c_str(), pProblem );
            return false;
        }
        _listNeed.push_back( std::move( def ) );
        return true;
    }

    bool NeedCatalog::loadAction( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bRead] = XMLFields::readProperties<NeedActionDef>( node, context );
        if ( bRead == false )
            return false;
        for ( const XMLNode child : node.children() )
        {
            if ( XMLNode::isSameName( child.getName(), "Change" ) == false )
            {
                context.addError( "NeedCatalog.UnknownElement", "<Action id=\"%#\"> has the unknown element <%#>", def._id.c_str(), child.getName() );
                return false;
            }
            auto [change, bChangeRead] = XMLFields::readProperties<NeedChangeDef>( child, context );
            if ( bChangeRead == false )
                return false;
            def._listChange.push_back( change );
        }
        const utf8* pProblem = findProblem( def );
        if ( pProblem != nullptr )
        {
            context.addError( "NeedCatalog.RefusedAction", "action '%#': %#", def._id.c_str(), pProblem );
            return false;
        }
        _listAction.push_back( std::move( def ) );
        return true;
    }

    bool NeedCatalog::loadBodyChannel( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bRead] = XMLFields::readProperties<NeedBodyChannelDef>( node, context );
        if ( bRead == false )
            return false;
        if ( findNeed( def._need ) == nullptr )
        {
            context.addError( "NeedCatalog.UnknownBodyChannelNeed", "<BodyChannel channel=\"%#\"> names the undeclared need '%#'", def._channel.c_str(), def._need.c_str() );
            return false;
        }
        _listBodyChannel.push_back( def );
        return true;
    }

    SW_MODULE_SHARED_ASSET_CACHE( NeedCatalog, NeedCatalog, SW_GAME_API, NeedCatalog::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<NeedCatalog>( MemoryTag::Game ) ) );
} // namespace sw
