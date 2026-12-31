#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/BarkState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    bool BarkLineDef::load( const XMLNode& node, ValidationContext& context )
    {
        auto [line, bRead] = XMLFields::readProperties<BarkLineDef>( node, context );
        *this              = std::move( line );
        const bool bLeaf   = XMLFields::hasOnlyFieldChildren<BarkLineDef>( node, context );
        const bool bWhen   = ConditionExpr::compile( _when, context.getSourceLabel(), _condition, GameFlags::makeNameResolver() );
        const bool bThen   = PlayerConditions::compileCalls( _then, context.getSourceLabel(), _listAction );
        if ( bWhen == false || bThen == false )
            context.addError( "Bark.LineInvalid", "<Line lineID='%#'> has a when or then that does not compile (see the error above)", _lineID.c_str() );
        return bRead && bLeaf && bWhen && bThen;
    }

    BarkState::BarkState()
        : _listRecord{}
        , _speakingLineID{}
        , _busy{}
        , _speakingPriority{ 0 }
        , _count{ 0 }
        , _requestCount{ 0 }
    {
    }

    bool BarkState::validateEvents( const vector<BarkLineDef>& listLine, vector_reference<const utf8* const> listEvent, const utf8* pOwnerName )
    {
        bool                  bValid = true;
        vector<hashed_string> listKnown;
        for ( const utf8* pEvent : listEvent )
        {
            listKnown.push_back( hashed_string( pEvent ) );
            if ( VectorUtil::findBy<&BarkLineDef::_event>( listLine, listKnown.back() ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "Bark.LineMissing", "'%#' 의 대사 표에 사건 '%#' 의 줄이 없습니다", pOwnerName, pEvent );
            bValid = false;
        }
        for ( const BarkLineDef& line : listLine )
        {
            if ( VectorUtil::contains( listKnown, line._event ) )
                continue;
            SW_LOG_ERROR_ID( "Bark.EventUnknown", "'%#' 의 대사 '%#' 가 아무도 내지 않는 사건 '%#' 를 기다립니다", pOwnerName, line._lineID.c_str(), line._event.c_str() );
            bValid = false;
        }
        return bValid;
    }

    const BarkLineDef* BarkState::request( const vector<BarkLineDef>& listLine, const hashed_string& eventName, const GameplayContext& context )
    {
        ++_requestCount;
        GameplayContext    lineContext       = context;
        const BarkLineDef* pPicked           = nullptr;
        uint32             pickedOrder       = 0;
        bool               bPickedNarrowLine = false; ///< 고른 줄에 조건이 있다
        for ( size_t lineIndex = 0; lineIndex < listLine.size(); ++lineIndex )
        {
            const BarkLineDef& line   = listLine[lineIndex];
            const LineRecord*  pFound = findRecord( line._lineID );
            const bool         bSkip  = line._event != eventName || ( pFound != nullptr && pFound->_cooldown.isActive() );
            if ( bSkip )
                continue;
            lineContext.setSeed( GameConditions::makeSeed( static_cast<int32>( _requestCount ), static_cast<int32>( lineIndex ) ) );
            if ( line._condition.evaluate( lineContext ) == false )
                continue;
            const uint32 order       = pFound != nullptr ? pFound->_order : 0;
            const bool   bNarrowLine = line._condition.isEmpty() == false;
            bool         bBetter     = pPicked == nullptr || line._priority > pPicked->_priority;
            if ( bBetter == false && line._priority == pPicked->_priority )
                bBetter = bNarrowLine != bPickedNarrowLine ? bNarrowLine : order < pickedOrder;
            if ( bBetter )
            {
                pPicked           = &line;
                pickedOrder       = order;
                bPickedNarrowLine = bNarrowLine;
            }
        }
        if ( pPicked == nullptr )
            return nullptr;
        const bool bBlocked = _busy.isActive() && pPicked->_priority <= _speakingPriority;
        if ( bBlocked )
            return nullptr;

        LineRecord* pRecord = VectorUtil::findBy<&LineRecord::_lineID>( _listRecord, pPicked->_lineID );
        if ( pRecord == nullptr )
        {
            _listRecord.push_back( LineRecord{ pPicked->_lineID, Countdown{}, 0 } );
            pRecord = &_listRecord.back();
        }
        pRecord->_cooldown.start( pPicked->_cooldown );
        pRecord->_order   = ++_count;
        _speakingLineID   = pPicked->_lineID;
        _speakingPriority = pPicked->_priority;
        _busy.start( pPicked->_length );

        ActionContext actionContext;
        actionContext._world = context;
        for ( const GameActionCall& call : pPicked->_listAction )
        {
            (void)call.invoke( actionContext ); // 실패는 동작 추적(`action.trace`)이 남긴다
        }
        return pPicked;
    }

    void BarkState::advance( GameSeconds deltaTime )
    {
        (void)_busy.update( deltaTime );
        for ( LineRecord& record : _listRecord )
        {
            (void)record._cooldown.update( deltaTime );
        }
    }

    const BarkState::LineRecord* BarkState::findRecord( const hashed_string& lineID ) const
    {
        return VectorUtil::findBy<&LineRecord::_lineID>( _listRecord, lineID );
    }

    XMLElementReadResult BarkCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<BarkCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&BarkCatalog::loadLine>( "Line" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool BarkCatalog::loadLine( const XMLNode& node, ValidationContext& context )
    {
        return GameDataXML::readInto( node, context, _listLine );
    }

    /** @brief `BarkCatalog` 의 데이터 파일 종류입니다. */
    SW_MODULE_SHARED_ASSET_CACHE( Bark, BarkCatalog, SW_GAME_API, BarkCatalog::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<BarkCatalog>( MemoryTag::Game ) ) );
} // namespace sw
