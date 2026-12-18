#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/SurvivalHorrorCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Gimmick.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct SurvivalHorrorCatalogInternal
        {
            /** @brief "a-b,c-d" 를 연결 목록으로 읽습니다. 모양이 틀린 연결은 @p context 에 오류로 적고 false 입니다. */
            [[nodiscard]] static bool readLinks( string_view text, vector<SurvivalHorrorClueLink>& outListLink, ValidationContext& context, const hashed_string& id )
            {
                outListLink.clear();
                bool bValid = true;
                StringUtil::forEachToken( text, XMLReadUtil::kListSeparators, [&]( string_view token )
                {
                    const size_t dash           = token.find( '-' );
                    const bool   bMalformedLink = dash == string_view::npos || dash == 0 || dash + 1 >= token.size();
                    // 단서를 자기 자신과 잇는 연결은 보드(`linkClues`)가 받지 않으므로 그런 추리는 풀 수 없다.
                    if ( bMalformedLink || token.substr( 0, dash ) == token.substr( dash + 1 ) )
                    {
                        context.addError( "SurvivalHorrorCatalog.DeductionBadLinkExpected", "deduction '%#' has a bad link '%#' (expected clueA-clueB)", id.c_str(), token );
                        bValid = false;
                        return;
                    }
                    SurvivalHorrorClueLink link;
                    link._first  = hashed_string( token.substr( 0, dash ) );
                    link._second = hashed_string( token.substr( dash + 1 ) );
                    outListLink.push_back( link );
                } );
                return bValid;
            }
        };
    } // namespace

    SurvivalHorrorCatalog::SurvivalHorrorCatalog()
        : _monsterCatalog{}
        , _lockCatalog{}
        , _sequenceCatalog{}
        , _documentCatalog{}
        , _deductionCatalog{}
        , _recipeCatalog{}
        , _rules{}
    {
    }

    const RecipeDef* SurvivalHorrorCatalog::findCombine( const hashed_string& firstItem, const hashed_string& secondItem ) const
    {
        const hashed_string station = getCombineStation();
        for ( const RecipeDef& recipe : _recipeCatalog.getAll() )
        {
            if ( recipe._station != station || recipe._inputs.getTotalCount() != 2 )
                continue;
            if ( firstItem == secondItem )
            {
                if ( recipe._inputs.getItemCount( firstItem ) == 2 )
                    return &recipe;
                continue;
            }
            if ( recipe._inputs.getItemCount( firstItem ) == 1 && recipe._inputs.getItemCount( secondItem ) == 1 )
                return &recipe;
        }
        return nullptr;
    }

    XMLElementReadResult SurvivalHorrorCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<SurvivalHorrorCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&SurvivalHorrorCatalog::_rules>( "Rules" ),
            Element::of<&SurvivalHorrorCatalog::loadCombine>( "Combine" ),
            Element::of<&SurvivalHorrorCatalog::_monsterCatalog>( "Monster" ),
            Element::of<&SurvivalHorrorCatalog::_lockCatalog>( "Lock" ),
            Element::of<&SurvivalHorrorCatalog::loadSequence>( "Sequence" ),
            Element::of<&SurvivalHorrorCatalog::loadDocument>( "Document" ),
            Element::of<&SurvivalHorrorCatalog::loadDeduction>( "Deduction" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        // 자물쇠 · 순서 퍼즐 · 추리는 세션의 풀린 집합 하나를 id 로 함께 쓴다. id 가 겹치면 하나를 풀 때 다른 것도 풀린 것이 되므로 파일째 거절한다.
        bool bSharedID = false;
        for ( const SurvivalHorrorSequenceDef& sequence : _sequenceCatalog.getAll() )
        {
            if ( _lockCatalog.find( sequence._id ) == nullptr )
                continue;
            context.addError( "SurvivalHorrorCatalog.PuzzleIDShared", "sequence '%#' shares its id with a lock - solved puzzles are kept by id", sequence._id.c_str() );
            bSharedID = true;
        }
        for ( const SurvivalHorrorDeductionDef& deduction : _deductionCatalog.getAll() )
        {
            if ( _lockCatalog.find( deduction._id ) == nullptr && _sequenceCatalog.find( deduction._id ) == nullptr )
                continue;
            context.addError( "SurvivalHorrorCatalog.PuzzleIDShared", "deduction '%#' shares its id with a lock or a sequence - solved puzzles are kept by id", deduction._id.c_str() );
            bSharedID = true;
        }
        return bSharedID ? XMLElementReadResult::makeFailed() : result;
    }

    bool SurvivalHorrorCatalog::loadCombine( const XMLNode& node, ValidationContext& context )
    {
        auto [combine, bCombineRead] = XMLFields::readProperties<SurvivalHorrorCombineDef>( node, context );
        if ( bCombineRead == false )
            return false;
        RecipeDef recipe;
        recipe._id      = combine._id;
        recipe._station = getCombineStation();
        recipe._inputs.addItem( combine._firstItem.key(), 1 );
        recipe._inputs.addItem( combine._secondItem.key(), 1 );
        recipe._outputs.addItem( combine._outItem.key(), combine._count );
        return GameDataXML::addUnique( recipe, context, _recipeCatalog );
    }

    bool SurvivalHorrorCatalog::loadSequence( const XMLNode& node, ValidationContext& context )
    {
        auto [sequence, bValid]   = XMLFields::readProperties<SurvivalHorrorSequenceDef>( node, context );
        const XMLNode circuitNode = node.findChild( "Gimmick" );
        // 회로 검증(노드 id · 종류 · 배선 · 매개변수)은 회로가 맡는다. 세션이 같은 기본 레지스트리로 짓는다(`SurvivalHorrorSession::initialize`).
        if ( circuitNode )
            bValid = sequence._circuit.load( circuitNode, context ) && Gimmick::validate( sequence._circuit, game::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry(), context ) && bValid;
        // 결과(Solved · Progress · Wrong)를 읽을 `Sequence` 노드가 꼭 하나여야 한다. 둘이면 어느 쪽이 퍼즐인지 정할 수 없다.
        const int32 orderCount = static_cast<int32>( VectorUtil::countBy<&GimmickNodeDef::_kind>( sequence._circuit.getNodes(), hashed_string( "Sequence" ) ) );
        if ( orderCount != 1 )
        {
            context.addError( "SurvivalHorrorCatalog.SequenceNeedsOneOrderNode", "sequence '%#' needs a <Gimmick> with exactly one Sequence node (it has %#)", sequence._id.c_str(), orderCount );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( sequence, context, _sequenceCatalog );
    }

    bool SurvivalHorrorCatalog::loadDocument( const XMLNode& node, ValidationContext& context )
    {
        auto [document, bDocumentRead] = XMLFields::readProperties<SurvivalHorrorDocumentDef>( node, context );
        if ( bDocumentRead == false )
            return false;
        return GameDataXML::addUnique( document, context, _documentCatalog );
    }

    bool SurvivalHorrorCatalog::loadDeduction( const XMLNode& node, ValidationContext& context )
    {
        auto [deduction, bValid] = XMLFields::readProperties<SurvivalHorrorDeductionDef>( node, context );
        bValid                   = SurvivalHorrorCatalogInternal::readLinks( node.getAttributeText( "links" ), deduction._listRequiredLink, context, deduction._id ) && bValid;
        return bValid && GameDataXML::addUnique( deduction, context, _deductionCatalog );
    }

    bool SurvivalHorrorCatalog::validateItems( const ItemCatalog& items ) const
    {
        bool bValid = true;
        for ( const LockDef& lock : _lockCatalog.getAll() )
        {
            if ( lock.needsKey() == false || items.find( lock._keyItem ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "SurvivalHorrorCatalog.UnknownKeyItem", "SurvivalHorrorCatalog: lock '%#' needs key '%#' - not in the item catalog", lock._id.c_str(), lock._keyItem.c_str() );
            bValid = false;
        }
        vector<hashed_string> listItemID;
        for ( const RecipeDef& recipe : _recipeCatalog.getAll() )
        {
            for ( const ItemStackList* pStacks : { &recipe._inputs, &recipe._outputs } )
            {
                pStacks->getItemIDs( listItemID );
                for ( const hashed_string& itemID : listItemID )
                {
                    if ( items.find( itemID ) != nullptr )
                        continue;
                    SW_LOG_ERROR_ID( "SurvivalHorrorCatalog.UnknownCombineItem", "SurvivalHorrorCatalog: combine '%#' uses '%#' - not in the item catalog", recipe._id.c_str(), itemID.c_str() );
                    bValid = false;
                }
            }
        }
        return bValid;
    }
} // namespace sw

namespace sw
{
    SW_ITEM_FRAGMENT( SurvivalHorrorItem, SurvivalHorrorItemFragment );

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<SurvivalHorrorCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( SurvivalHorrorCatalog, SurvivalHorrorCatalog, SW_KIT_API, SurvivalHorrorCatalog::kAssetType.withLoader( AssetTypeLoader::of<SurvivalHorrorCatalog>( MemoryTag::Game ) ) );
} // namespace sw
