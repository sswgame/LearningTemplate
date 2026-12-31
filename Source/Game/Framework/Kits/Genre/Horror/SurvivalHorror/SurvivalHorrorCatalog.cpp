#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/SurvivalHorrorCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Gimmick.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        /** @brief 조합 작업대 이름(`Combine`)을 반환합니다. */
        hashed_string getRecipeStation()
        { return hashed_string( "Combine" ); }
    } // namespace

    /** @brief `<Combine id="mixGR" a="herbGreen" b="herbRed" out="herbMix" count="1"/>` 의 스키마입니다(읽은 뒤 기반 `RecipeDef` 로 옮긴다). */
    REFLECT()
    struct SurvivalHorrorRecipeDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "a", Required )
        CatalogKey<ItemDef> _firstItem{};
        PROPERTY( Name = "b", Required )
        CatalogKey<ItemDef> _secondItem{};
        PROPERTY( Name = "out", Required )
        CatalogKey<ItemDef> _outItem{};
        PROPERTY( Min = 1 )
        int32 _count{ 1 };
    };

    SurvivalHorrorCatalog::SurvivalHorrorCatalog()
        : _sequenceCatalog{}
        , _deductionCatalog{}
        , _recipeCatalog{}
    {
    }

    const RecipeDef* SurvivalHorrorCatalog::findRecipe( const hashed_string& firstItem, const hashed_string& secondItem ) const
    {
        const hashed_string station = getRecipeStation();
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
            Element::of<&SurvivalHorrorCatalog::loadCombine>( "Combine" ),
            Element::of<&SurvivalHorrorCatalog::loadSequence>( "Sequence" ),
            Element::of<&SurvivalHorrorCatalog::loadDeduction>( "Deduction" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows.with( kArrElement ) );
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
        auto [combine, bCombineRead] = XMLFields::readProperties<SurvivalHorrorRecipeDef>( node, context );
        if ( bCombineRead == false )
            return false;
        RecipeDef recipe;
        recipe._id      = combine._id;
        recipe._station = getRecipeStation();
        recipe._inputs.addItem( combine._firstItem.key(), 1 );
        recipe._inputs.addItem( combine._secondItem.key(), 1 );
        recipe._outputs.addItem( combine._outItem.key(), combine._count );
        return GameDataXML::addUnique( recipe, context, _recipeCatalog );
    }

    bool SurvivalHorrorCatalog::loadSequence( const XMLNode& node, ValidationContext& context )
    {
        auto [sequence, bValid]   = XMLFields::readProperties<SurvivalHorrorSequenceDef>( node, context, nullptr, []( const utf8* pName )
        { return XMLNode::isSameName( pName, "Gimmick" ); } );
        bValid                    = node.reportRepeatedChild( "Gimmick", context ) && bValid;
        const XMLNode circuitNode = node.findChild( "Gimmick" );
        // 회로 검증(노드 id · 종류 · 배선 · 매개변수)은 회로가 맡는다. 세션이 같은 기본 레지스트리로 짓는다(`SurvivalHorrorSession::initialize`).
        if ( circuitNode )
            bValid = sequence._circuit.load( circuitNode, context ) && Gimmick::validate( sequence._circuit, GameInstanceSubsystem::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry(), context ) && bValid;
        // 결과(Solved · Progress · Wrong)를 읽을 `Sequence` 노드가 꼭 하나여야 한다. 둘이면 어느 쪽이 퍼즐인지 정할 수 없다.
        const int32 orderCount = VectorUtil::countBy<&GimmickDef::NodeDef::_type>( sequence._circuit.getNodes(), hashed_string( "Sequence" ) );
        if ( orderCount != 1 )
        {
            context.addError( "SurvivalHorrorCatalog.SequenceNeedsOneOrderNode", "sequence '%#' needs a <Gimmick> with exactly one Sequence node (it has %#)", sequence._id.c_str(), orderCount );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( sequence, context, _sequenceCatalog );
    }

    bool SurvivalHorrorCatalog::loadDeduction( const XMLNode& node, ValidationContext& context )
    {
        auto [deduction, bValid] = XMLFields::readProperties<SurvivalHorrorDeductionDef>( node, context );
        for ( const ClueLink& link : deduction._listRequiredLink )
        {
            // 자기 자신과의 연결은 보드가 받지 않으므로 그런 결론은 낼 수 없다.
            if ( link._first != link._second )
                continue;
            context.addError( "SurvivalHorrorCatalog.DeductionSelfLink", "추리 '%#' 이 단서 '%#' 을 자기 자신과 잇는다", deduction._id.c_str(), link._first.c_str() );
            bValid = false;
        }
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

    SW_STATIC_REGISTRATION( ItemFragmentRegistration, SurvivalHorrorItem, ItemFragmentRegistration::of<SurvivalHorrorItemFragment>() );

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<SurvivalHorrorCatalog>::load`). */
    SW_MODULE_SHARED_ASSET_CACHE( SurvivalHorrorCatalog, SurvivalHorrorCatalog, SW_KIT_API, SurvivalHorrorCatalog::kAssetType.withLoader( AssetTypeLoader::of<SurvivalHorrorCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "SurvivalHorrorCatalog.cpp.gen.inl"
