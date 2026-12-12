#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/BehaviorTree.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Behavior/ActionRegistry.h"
#include "Engine/Behavior/ConditionRegistry.h"
#include "Engine/Navigation/INavMover.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Character/AI/BehaviorTreeNodeData.h"
#include "Game/Framework/Runtime/Character/AI/Blackboard.h"

#include <limits>
#include <utility>

namespace sw
{
    namespace
    {
        struct BehaviorTreeInternal
        {
            /** @brief 값이 없으면 NaN 이라 어떤 비교도 참이 아니다 — 없는 키를 0 으로 보지 않는다(있는지는 `hasBlackboard` 로 묻는다). */
            static float64 readBlackboard( const GameplayContext& context, const ConditionNameArgument& args )
            {
                const Blackboard*      pBlackboard = context.find<BlackboardSlot>();
                const BlackboardValue* pValue      = pBlackboard != nullptr ? pBlackboard->findValue( args._name ) : nullptr;
                const bool             bSet        = pValue != nullptr && pValue->_type != BlackboardValueKind::None;
                return bSet ? static_cast<float64>( pValue->computeNumeric() ) : std::numeric_limits<float64>::quiet_NaN();
            }

            static bool hasBlackboard( const GameplayContext& context, const ConditionNameArgument& args )
            {
                const Blackboard*      pBlackboard = context.find<BlackboardSlot>();
                const BlackboardValue* pValue      = pBlackboard != nullptr ? pBlackboard->findValue( args._name ) : nullptr;
                if ( pValue == nullptr )
                    return false;
                // 오브젝트는 0(없음)이면, 참거짓은 false 면 없는 것으로 본다(언리얼 Is Set, `Blackboard::isSet` 과 같은 규칙).
                if ( pValue->_type == BlackboardValueKind::Object )
                    return pValue->_object != 0;
                if ( pValue->_type == BlackboardValueKind::Bool )
                    return pValue->_int != 0;
                return pValue->_type != BlackboardValueKind::None;
            }

            static ActionResult runSetBlackboard( ActionContext& context, const BlackboardSetParams& params )
            {
                Blackboard* pBlackboard = context._world.find<BlackboardWriteSlot>();
                return pBlackboard != nullptr && pBlackboard->setNumberByName( params._key, params._value ) ? ActionResult::Succeeded : ActionResult::Failed;
            }

            static ActionResult runClearBlackboard( ActionContext& context, const BlackboardClearParams& params )
            {
                Blackboard* pBlackboard = context._world.find<BlackboardWriteSlot>();
                return pBlackboard != nullptr && pBlackboard->clearByName( params._key ) ? ActionResult::Succeeded : ActionResult::Failed;
            }

            static ActionResult runAddBlackboard( ActionContext& context, const BlackboardAddParams& params )
            {
                Blackboard*            pBlackboard = context._world.find<BlackboardWriteSlot>();
                const BlackboardValue* pCurrent    = pBlackboard != nullptr ? pBlackboard->findValue( params._key ) : nullptr;
                if ( pCurrent == nullptr || pCurrent->_type == BlackboardValueKind::None )
                    return ActionResult::Failed;
                return pBlackboard->setNumberByName( params._key, pCurrent->computeNumeric() + params._value ) ? ActionResult::Succeeded : ActionResult::Failed;
            }

            static ActionResult runCopyBlackboard( ActionContext& context, const BlackboardCopyParams& params )
            {
                Blackboard* pBlackboard = context._world.find<BlackboardWriteSlot>();
                return pBlackboard != nullptr && pBlackboard->copyByName( params._from, params._to ) ? ActionResult::Succeeded : ActionResult::Failed;
            }

            /** @brief 트리가 이름으로 부르는 키 @p name 이 @p blackboard 에 선언돼 있고, @p need 가 `None` 이 아니면 그 종류인지 봅니다. 틀리면 오류를 남기고 false 입니다. */
            static bool validateKey( const Blackboard& blackboard, const hashed_string& name, BlackboardValueKind need, string_view treeName )
            {
                const BlackboardValueKind kind = blackboard.getDeclaredKind( name );
                if ( kind == BlackboardValueKind::None )
                {
                    SW_LOG_ERROR_ID( "BehaviorTree.UndeclaredBlackboardKey", "behavior tree '%#' uses blackboard key '%#' that its owner does not declare", treeName, name.c_str() );
                    return false;
                }
                if ( need != BlackboardValueKind::None && kind != need )
                {
                    SW_LOG_ERROR_ID( "BehaviorTree.BlackboardKeyKind", "behavior tree '%#' needs blackboard key '%#' of kind %# but it is declared as %#", treeName, name.c_str(),
                                     static_cast<uint32>( need ), static_cast<uint32>( kind ) );
                    return false;
                }
                return true;
            }

            static bool validateNumberKey( const Blackboard& blackboard, const hashed_string& name, string_view treeName )
            {
                if ( validateKey( blackboard, name, BlackboardValueKind::None, treeName ) == false )
                    return false;
                const BlackboardValueKind kind        = blackboard.getDeclaredKind( name );
                const bool                bNumberKind = kind == BlackboardValueKind::Float || kind == BlackboardValueKind::Int || kind == BlackboardValueKind::Bool;
                if ( bNumberKind )
                    return true;
                SW_LOG_ERROR_ID( "BehaviorTree.BlackboardKeyKind", "behavior tree '%#' needs blackboard key '%#' to be a number (float, int or bool)", treeName, name.c_str() );
                return false;
            }

            /** @brief 동작 호출 하나의 키 칸(@p keys)을 선언과 대조합니다. 칸 구조체가 키 목록의 것과 다르면 등록이 어긋난 것이라 오류입니다. */
            static bool validateActionKeys( const Blackboard& blackboard, const BlackboardActionKeys& keys, const ActionEntry& entry, const void* pParams, string_view treeName )
            {
                if ( keys._pParamsOps != entry._pParamsOps || pParams == nullptr )
                {
                    SW_LOG_ERROR_ID( "BehaviorTree.BlackboardActionKeysMismatch", "behavior tree '%#': blackboard key fields of action '%#' are registered for another params struct", treeName, entry._pName );
                    return false;
                }
                bool                bValid    = true;
                BlackboardValueKind firstKind = BlackboardValueKind::None;
                for ( uint32 index = 0; index < keys._keyParamCount; ++index )
                {
                    const BlackboardKeyParam& field = keys._pKeyParams[index];
                    const hashed_string&      name  = field._pRead( pParams );
                    switch ( field._need )
                    {
                        case BlackboardKeyNeed::Any:
                            bValid = validateKey( blackboard, name, BlackboardValueKind::None, treeName ) && bValid;
                            break;
                        case BlackboardKeyNeed::Number:
                            bValid = validateNumberKey( blackboard, name, treeName ) && bValid;
                            break;
                        case BlackboardKeyNeed::Vector:
                            bValid = validateKey( blackboard, name, BlackboardValueKind::Vector, treeName ) && bValid;
                            break;
                        case BlackboardKeyNeed::SameKindAsFirst:
                            // 첫 칸이 틀렸으면 이미 오류다 — 종류를 모르는 채 같은 오류를 또 내지 않는다.
                            bValid = firstKind != BlackboardValueKind::None && validateKey( blackboard, name, firstKind, treeName ) && bValid;
                            break;
                    }
                    if ( index == 0 )
                        firstKind = blackboard.getDeclaredKind( name );
                }
                return bValid;
            }

            static bool shouldAbortSelf( BehaviorAbortMode mode ) { return mode == BehaviorAbortMode::Self || mode == BehaviorAbortMode::Both; }
            static bool shouldAbortLowerPriority( BehaviorAbortMode mode ) { return mode == BehaviorAbortMode::LowerPriority || mode == BehaviorAbortMode::Both; }
        };
    } // namespace

    SW_CONDITION( blackboard, ConditionNameArgument, &BehaviorTreeInternal::readBlackboard );
    SW_CONDITION( hasBlackboard, ConditionNameArgument, &BehaviorTreeInternal::hasBlackboard );
    SW_GAME_ACTION( BlackboardSet, "blackboard.set", BlackboardSetParams, &BehaviorTreeInternal::runSetBlackboard );
    SW_GAME_ACTION( BlackboardClear, "blackboard.clear", BlackboardClearParams, &BehaviorTreeInternal::runClearBlackboard );
    SW_GAME_ACTION( BlackboardAdd, "blackboard.add", BlackboardAddParams, &BehaviorTreeInternal::runAddBlackboard );
    SW_GAME_ACTION( BlackboardCopy, "blackboard.copy", BlackboardCopyParams, &BehaviorTreeInternal::runCopyBlackboard );
    SW_BLACKBOARD_ACTION_KEYS( BlackboardSet, "blackboard.set", BlackboardSetParams, BlackboardKeyParam::make<BlackboardSetParams, &BlackboardSetParams::_key>( BlackboardKeyNeed::Number ) );
    SW_BLACKBOARD_ACTION_KEYS( BlackboardClear, "blackboard.clear", BlackboardClearParams, BlackboardKeyParam::make<BlackboardClearParams, &BlackboardClearParams::_key>( BlackboardKeyNeed::Any ) );
    SW_BLACKBOARD_ACTION_KEYS( BlackboardAdd, "blackboard.add", BlackboardAddParams, BlackboardKeyParam::make<BlackboardAddParams, &BlackboardAddParams::_key>( BlackboardKeyNeed::Number ) );
    SW_BLACKBOARD_ACTION_KEYS( BlackboardCopy, "blackboard.copy", BlackboardCopyParams, BlackboardKeyParam::make<BlackboardCopyParams, &BlackboardCopyParams::_from>( BlackboardKeyNeed::Any ),
                               BlackboardKeyParam::make<BlackboardCopyParams, &BlackboardCopyParams::_to>( BlackboardKeyNeed::SameKindAsFirst ) );
    SW_DEFINE_LOCKED_REGISTRATION_LIST( BlackboardActionKeys::getEntries, const BlackboardActionKeys, "BlackboardActionKeys", RegistrationOrder::Insertion, true, TextCase::IgnoreCase )
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // BehaviorTree
    // ------------------------------------------------------------------------------
    BehaviorTree::BehaviorTree()
        : _listNode{}
    {
    }

    expected<int32> BehaviorTree::addNode( optional<int32> parent, BehaviorNodeKind type, const utf8* pName )
    {
        if ( parent.has_value() == false && _listNode.empty() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a behavior tree has one root" } );
        const bool bParentMissing = parent.has_value() && ( *parent < 0 || *parent >= static_cast<int32>( _listNode.size() ) );
        if ( bParentMissing )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the parent node does not exist" } );
        const int32  index = static_cast<int32>( _listNode.size() );
        BehaviorNode node;
        node._type   = type;
        node._name   = pName != nullptr ? pName : "";
        node._parent = parent;
        _listNode.push_back( node );
        if ( parent.has_value() )
        {
            // 형제 목록 끝에 붙인다 — 더한 순서가 우선순위다.
            BehaviorNode& parentNode = _listNode[static_cast<size_t>( *parent )];
            if ( parentNode._firstChild.has_value() == false )
            {
                parentNode._firstChild = index;
            }
            else
            {
                int32 sibling = *parentNode._firstChild;
                while ( _listNode[static_cast<size_t>( sibling )]._nextSibling.has_value() )
                {
                    sibling = *_listNode[static_cast<size_t>( sibling )]._nextSibling;
                }
                _listNode[static_cast<size_t>( sibling )]._nextSibling = index;
            }
        }
        return index;
    }

    expected<int32> BehaviorTree::addSelector( optional<int32> parent, const utf8* pName, bool bReactive )
    {
        const expected<int32> index = addNode( std::move( parent ), BehaviorNodeKind::Selector, pName );
        if ( index.has_value() )
            _listNode[static_cast<size_t>( *index )]._bReactive = bReactive ? SW_TRUE : SW_FALSE;
        return index;
    }

    expected<int32> BehaviorTree::addSequence( optional<int32> parent, const utf8* pName )
    {
        return addNode( std::move( parent ), BehaviorNodeKind::Sequence, pName );
    }

    expected<int32> BehaviorTree::addInverter( optional<int32> parent )
    {
        return addNode( std::move( parent ), BehaviorNodeKind::Inverter, "Inverter" );
    }

    expected<int32> BehaviorTree::addForceSuccess( optional<int32> parent )
    {
        return addNode( std::move( parent ), BehaviorNodeKind::ForceSuccess, "ForceSuccess" );
    }

    expected<int32> BehaviorTree::addRepeat( optional<int32> parent, int32 count )
    {
        const expected<int32> index = addNode( std::move( parent ), BehaviorNodeKind::Repeat, "Repeat" );
        if ( index.has_value() )
            _listNode[static_cast<size_t>( *index )]._count = MathUtil::max( 0, count );
        return index;
    }

    expected<int32> BehaviorTree::addCooldown( optional<int32> parent, Duration duration )
    {
        const expected<int32> index = addNode( std::move( parent ), BehaviorNodeKind::Cooldown, "Cooldown" );
        if ( index.has_value() )
            _listNode[static_cast<size_t>( *index )]._durationSeconds = duration > Duration::zero() ? duration : Duration::zero();
        return index;
    }

    expected<int32> BehaviorTree::addTimeLimit( optional<int32> parent, Duration duration )
    {
        const expected<int32> index = addNode( std::move( parent ), BehaviorNodeKind::TimeLimit, "TimeLimit" );
        if ( index.has_value() )
            _listNode[static_cast<size_t>( *index )]._durationSeconds = duration > Duration::zero() ? duration : Duration::zero();
        return index;
    }

    expected<int32> BehaviorTree::addBlackboardConditionNamed( optional<int32> parent, const utf8* pKey, CompareOp compare, float32 value, BehaviorAbortMode abortMode )
    {
        // 코드로 짓는 트리도 데이터 트리와 같은 등록 조건을 쓴다. 키를 식 글로 잇지 않는다(버퍼에서 잘리고 키 글자가 식을 바꾼다).
        ConditionExpr        condition;
        const expected<void> appended = condition.appendCall( "blackboard", { pKey } );
        if ( appended.has_value() == false )
            return unexpected( appended.error() );
        condition.appendCompare( compare, value );
        return addConditionDecorator( std::move( parent ), pKey, condition, abortMode );
    }

    expected<int32> BehaviorTree::addBlackboardPresenceNamed( optional<int32> parent, const utf8* pKey, bool bSet, BehaviorAbortMode abortMode )
    {
        ConditionExpr        condition;
        const expected<void> appended = condition.appendCall( "hasBlackboard", { pKey }, bSet == false );
        if ( appended.has_value() == false )
            return unexpected( appended.error() );
        return addConditionDecorator( std::move( parent ), pKey, condition, abortMode );
    }

    expected<int32> BehaviorTree::addConditionDecorator( optional<int32> parent, const utf8* pName, const ConditionExpr& condition, BehaviorAbortMode abortMode )
    {
        const expected<int32> index = addNode( std::move( parent ), BehaviorNodeKind::BlackboardCondition, pName );
        if ( index.has_value() == false )
            return index;
        BehaviorNode& node = _listNode[static_cast<size_t>( *index )];
        node._condition    = condition;
        node._abortMode    = abortMode;
        return index;
    }

    expected<int32> BehaviorTree::addAction( optional<int32> parent, const utf8* pName, const GameActionCall& action )
    {
        const expected<int32> index = addNode( std::move( parent ), BehaviorNodeKind::Action, pName );
        if ( index.has_value() )
            _listNode[static_cast<size_t>( *index )]._action = action;
        return index;
    }

    expected<int32> BehaviorTree::addCondition( optional<int32> parent, const utf8* pName, const ConditionExpr& condition )
    {
        const expected<int32> index = addNode( std::move( parent ), BehaviorNodeKind::Condition, pName );
        if ( index.has_value() )
            _listNode[static_cast<size_t>( *index )]._condition = condition;
        return index;
    }

    expected<int32> BehaviorTree::addSubTreeSlot( optional<int32> parent, const utf8* pName, const hashed_string& slot )
    {
        const expected<int32> index = addNode( std::move( parent ), BehaviorNodeKind::SubTree, pName );
        if ( index.has_value() )
            _listNode[static_cast<size_t>( *index )]._key = slot;
        return index;
    }

    expected<int32> BehaviorTree::addAction( optional<int32> parent, const utf8* pName, BehaviorTaskFunction function )
    {
        const expected<int32> index = addNode( std::move( parent ), BehaviorNodeKind::Action, pName );
        if ( index.has_value() )
            _listNode[static_cast<size_t>( *index )]._function = function;
        return index;
    }

    expected<int32> BehaviorTree::addCondition( optional<int32> parent, const utf8* pName, BehaviorTaskFunction function )
    {
        const expected<int32> index = addNode( std::move( parent ), BehaviorNodeKind::Condition, pName );
        if ( index.has_value() )
            _listNode[static_cast<size_t>( *index )]._function = function;
        return index;
    }

    expected<int32> BehaviorTree::addWait( optional<int32> parent, Duration duration )
    {
        const expected<int32> index = addNode( std::move( parent ), BehaviorNodeKind::Wait, "Wait" );
        if ( index.has_value() )
            _listNode[static_cast<size_t>( *index )]._durationSeconds = duration > Duration::zero() ? duration : Duration::zero();
        return index;
    }

    expected<int32> BehaviorTree::addMoveTo( optional<int32> parent, const hashed_string& destinationKey, float32 repathDistance )
    {
        const expected<int32> index = addNode( std::move( parent ), BehaviorNodeKind::MoveTo, destinationKey.c_str() );
        if ( index.has_value() == false )
            return index;
        BehaviorNode& node   = _listNode[static_cast<size_t>( *index )];
        node._key            = destinationKey;
        node._repathDistance = MathUtil::max( 0.0f, repathDistance );
        return index;
    }

    bool BehaviorTree::isDecorator( int32 index ) const
    {
        switch ( getNode( index )._type )
        {
            case BehaviorNodeKind::Inverter:
            case BehaviorNodeKind::ForceSuccess:
            case BehaviorNodeKind::Repeat:
            case BehaviorNodeKind::Cooldown:
            case BehaviorNodeKind::TimeLimit:
            case BehaviorNodeKind::BlackboardCondition:
                return true;
            case BehaviorNodeKind::Selector:
            case BehaviorNodeKind::Sequence:
            case BehaviorNodeKind::Action:
            case BehaviorNodeKind::Condition:
            case BehaviorNodeKind::Wait:
            case BehaviorNodeKind::MoveTo:
            case BehaviorNodeKind::SubTree:
                return false;
        }
        return false;
    }

    bool BehaviorTree::validateBlackboard( const Blackboard& blackboard, string_view treeName ) const
    {
        using Internal                                = BehaviorTreeInternal;
        constexpr ConditionFunction kReadFunction     = &ConditionThunk<ConditionNameArgument, &Internal::readBlackboard>::call;
        constexpr ConditionFunction kPresenceFunction = &ConditionThunk<ConditionNameArgument, &Internal::hasBlackboard>::call;
        bool                        bValid            = true;
        for ( const BehaviorNode& node : _listNode )
        {
            node._condition.forEachCall( [&]( ConditionFunction function, const void* pArgs )
            {
                if ( function == kReadFunction || function == kPresenceFunction )
                    bValid = Internal::validateKey( blackboard, static_cast<const ConditionNameArgument*>( pArgs )->_name, BlackboardValueKind::None, treeName ) && bValid;
            } );
            if ( node._type == BehaviorNodeKind::MoveTo )
                bValid = Internal::validateKey( blackboard, node._key, BlackboardValueKind::Vector, treeName ) && bValid;
            const ActionEntry*          pEntry = node._action.getEntry();
            const BlackboardActionKeys* pKeys  = pEntry != nullptr ? NamedEntryRegistry<BlackboardActionKeys>::find( pEntry->_pName ) : nullptr;
            if ( pKeys == nullptr )
                continue;
            bValid = Internal::validateActionKeys( blackboard, *pKeys, *pEntry, node._action.getParams(), treeName ) && bValid;
        }
        return bValid;
    }

    bool BehaviorTree::isValid() const
    {
        if ( _listNode.empty() )
            return false;
        for ( int32 index = 0; index < getNodeCount(); ++index )
        {
            const BehaviorNode& node       = getNode( index );
            int32               childCount = 0;
            for ( optional<int32> child = node._firstChild; child.has_value(); child = getNode( *child )._nextSibling )
            {
                ++childCount;
            }
            const bool bComposite = node._type == BehaviorNodeKind::Selector || node._type == BehaviorNodeKind::Sequence;
            const bool bLeaf      = node._type == BehaviorNodeKind::Action || node._type == BehaviorNodeKind::Condition || node._type == BehaviorNodeKind::Wait ||
                               node._type == BehaviorNodeKind::MoveTo || node._type == BehaviorNodeKind::SubTree;
            // 코드로 지은 잎은 함수를, 데이터로 지은 잎은 동작 · 식을 든다.
            const bool bMissingAction    = node._type == BehaviorNodeKind::Action && node._function == nullptr && node._action.isValid() == false;
            const bool bMissingCondition = node._type == BehaviorNodeKind::Condition && node._function == nullptr && node._condition.isEmpty();
            const bool bNeedsKey         = node._type == BehaviorNodeKind::MoveTo || node._type == BehaviorNodeKind::SubTree;
            if ( bComposite && childCount == 0 )
                return false;
            if ( isDecorator( index ) && childCount != 1 )
                return false;
            const bool bLeafInvalid = childCount != 0 || bMissingAction || bMissingCondition;
            if ( bLeaf && bLeafInvalid )
                return false;
            if ( bNeedsKey && node._key.empty() )
                return false;
        }
        return true;
    }

    bool BehaviorTree::evaluateCondition( const BehaviorNode& node, const GameplayContext& context )
    {
        return node._condition.evaluate( context );
    }

    // ------------------------------------------------------------------------------
    // BehaviorTreeRunner
    // ------------------------------------------------------------------------------
    BehaviorTreeRunner::BehaviorTreeRunner()
        : _pTree{ nullptr }
        , _context{}
        , _actionContext{}
        , _world{}
        , _listSlot{}
        , _listCursor{}
        , _listTimer{}
        , _listCooldownUntil{}
        , _listCounter{}
        , _listActive{}
        , _listLastCondition{}
        , _listMoveTarget{}
        , _listMoveSerial{}
        , _pMoveSerial{ &_ownMoveSerial }
        , _ownMoveSerial{ 0 }
        , _elapsedTime{ 0.0f }
        , _tickCount{ 0 }
        , _activeLeaf{}
        , _lastSucceededLeaf{}
    {
    }

    void BehaviorTreeRunner::initialize( const BehaviorTree* pTree )
    {
        _pTree                 = pTree;
        const size_t nodeCount = pTree != nullptr ? static_cast<size_t>( pTree->getNodeCount() ) : 0;
        _listCursor.assign( nodeCount, 0 );
        _listTimer.assign( nodeCount, 0.0f );
        _listCooldownUntil.assign( nodeCount, -1.0e30f );
        _listCounter.assign( nodeCount, 0 );
        _listActive.assign( nodeCount, SW_FALSE );
        _listLastCondition.assign( nodeCount, SW_FALSE );
        _listMoveTarget.assign( nodeCount, float3{} );
        _listMoveSerial.assign( nodeCount, 0 );
        _elapsedTime = 0.0f;
        _activeLeaf.reset();
        _lastSucceededLeaf.reset();
    }

    void BehaviorTreeRunner::reset()
    {
        if ( _pTree != nullptr && _pTree->getNodeCount() > 0 )
            abortNode( 0 );
        _activeLeaf.reset();
        _lastSucceededLeaf.reset();
    }

    void BehaviorTreeRunner::shiftWorldOrigin( const float3& delta )
    {
        for ( float3& target : _listMoveTarget )
        {
            target = target + delta;
        }
    }

    void BehaviorTreeRunner::captureState( BehaviorTreeRunnerState& outState ) const
    {
        outState._listCursor        = _listCursor;
        outState._listTimer         = _listTimer;
        outState._listCooldownUntil = _listCooldownUntil;
        outState._listCounter       = _listCounter;
        outState._listActive        = _listActive;
        outState._listLastCondition = _listLastCondition;
        outState._listMoveTarget    = _listMoveTarget;
        outState._listMoveSerial    = _listMoveSerial;
        outState._ownMoveSerial     = _ownMoveSerial;
        outState._elapsedTime       = _elapsedTime;
        outState._tickCount         = _tickCount;
    }

    bool BehaviorTreeRunner::restoreState( const BehaviorTreeRunnerState& state )
    {
        // 목록 길이는 서로 같다(`BehaviorTreeRunnerState::serializeState` 가 읽을 때 봤다) — 하나만 노드 수와 견준다.
        const size_t nodeCount    = _pTree != nullptr ? static_cast<size_t>( _pTree->getNodeCount() ) : 0;
        const bool   bSizesDiffer = state._listActive.size() != nodeCount || state._listCursor.size() != nodeCount;
        if ( state.isStarted() && bSizesDiffer )
            return false;
        if ( state.isStarted() )
        {
            _listCursor        = state._listCursor;
            _listTimer         = state._listTimer;
            _listCooldownUntil = state._listCooldownUntil;
            _listCounter       = state._listCounter;
            _listActive        = state._listActive;
            _listLastCondition = state._listLastCondition;
            _listMoveTarget    = state._listMoveTarget;
            _listMoveSerial    = state._listMoveSerial;
        }
        else
        {
            initialize( nullptr ); // 첫 틱 전에 뜬 상태다. 트리를 받기 전으로 돌아가야 다시 뜬 바이트가 같다(목록을 채우면 isStarted 가 뒤집힌다)
        }
        _ownMoveSerial = state._ownMoveSerial;
        _elapsedTime   = state._elapsedTime;
        _tickCount     = state._tickCount;
        _activeLeaf.reset();
        _lastSucceededLeaf.reset();
        return true;
    }

    void BehaviorTreeRunnerState::serializeState( StateIO& io )
    {
        io.list( _listCursor );
        io.list( _listTimer );
        io.list( _listCooldownUntil );
        io.list( _listCounter );
        io.list( _listActive );
        io.list( _listLastCondition );
        io.list( _listMoveTarget, uint32( sizeof( float32 ) * 3 ), [&io]( float3& target )
        { io.value( target ); } );
        io.list( _listMoveSerial );
        io.value( _ownMoveSerial );
        io.value( _elapsedTime );
        io.value( _tickCount );
        if ( io.isWriting() )
            return;
        const size_t nodeCount   = _listActive.size();
        const bool   bSameLength = _listCursor.size() == nodeCount && _listTimer.size() == nodeCount && _listCooldownUntil.size() == nodeCount && _listCounter.size() == nodeCount &&
                                 _listLastCondition.size() == nodeCount && _listMoveTarget.size() == nodeCount && _listMoveSerial.size() == nodeCount;
        bool bInRange = _tickCount >= 0;
        for ( size_t index = 0; bSameLength && index < nodeCount; ++index )
        {
            bInRange = bInRange && _listActive[index] <= SW_TRUE && _listLastCondition[index] <= SW_TRUE && _listCursor[index] >= 0 && _listCounter[index] >= 0;
        }
        (void)io.check( bSameLength && bInRange );
    }

    const utf8* BehaviorTreeRunner::getActiveLeafName() const
    {
        const optional<int32> leaf = _activeLeaf.has_value() ? _activeLeaf : _lastSucceededLeaf;
        return _pTree != nullptr && leaf.has_value() ? _pTree->getNode( *leaf )._name.c_str() : "";
    }

    ActionResult BehaviorTreeRunner::tick( Blackboard& blackboard, void* pOwner, float32 deltaTime )
    {
        const bool bInvalidTreeState = _pTree == nullptr || _pTree->getNodeCount() == 0 || static_cast<int32>( _listActive.size() ) != _pTree->getNodeCount();
        if ( bInvalidTreeState )
            return ActionResult::Failed;
        _elapsedTime += deltaTime;
        _context._pBlackboard = &blackboard;
        _context._pOwner      = pOwner;
        _context._deltaTime   = deltaTime;
        GameplayContext world = _world;
        world.set<BlackboardSlot>( &blackboard );
        world.set<BlackboardWriteSlot>( &blackboard );
        world.setSeed( GameConditions::makeSeed( _tickCount, 0 ) );
        // 시간이 멈춘 틱을 세면 로딩 · 일시 정지 길이에 따라 확률 조건이 달라진다. 씨앗 재료라 끝에서 0 으로 감는다(int32 넘침 없이).
        if ( deltaTime > 0.0f )
            _tickCount = _tickCount < MathUtil::kMaxInt32 ? _tickCount + 1 : 0;
        _actionContext._world     = world;
        _actionContext._pOwner    = pOwner;
        _actionContext._deltaTime = deltaTime;
        if ( pollHigherPriorityTrigger() )
            abortNode( 0 ); // 우선순위 높은 가지가 깨어났다 — 처음부터 다시 고른다
        _activeLeaf.reset();
        _lastSucceededLeaf.reset();
        return tickNode( 0 );
    }

    bool BehaviorTreeRunner::pollHigherPriorityTrigger()
    {
        // 틱이 끝난 뒤 켜져 있는 노드는 도는(Running) 가지뿐이고 번호가 가장 뒤인 것이 그 끝이다.
        // 도는 잎(`_activeLeaf`)으로 보면 바로 끝나는 작업을 되풀이하는 가지(`Repeat`)는 도는 잎이 없어 영영 멈추지 못한다.
        optional<int32> lastActive;
        for ( int32 index = 0; index < _pTree->getNodeCount(); ++index )
        {
            if ( _listActive[static_cast<size_t>( index )] != SW_FALSE )
                lastActive = index;
        }
        bool bTriggered = false;
        for ( int32 index = 0; index < _pTree->getNodeCount(); ++index )
        {
            const BehaviorNode& node = _pTree->getNode( index );
            if ( node._type != BehaviorNodeKind::BlackboardCondition || BehaviorTreeInternal::shouldAbortLowerPriority( node._abortMode ) == false )
                continue;
            const uint8 bNow                                 = BehaviorTree::evaluateCondition( node, _actionContext._world ) ? SW_TRUE : SW_FALSE;
            const bool  bRisen                               = bNow != SW_FALSE && _listLastCondition[static_cast<size_t>( index )] == SW_FALSE;
            _listLastCondition[static_cast<size_t>( index )] = bNow;
            // 노드 번호가 앞 = 깊이 우선 순서가 앞 = 우선순위가 높다. 도는 가지 안의 조건(자기 조상)은 Self 쪽 일이다.
            const bool bHigherPriorityRisen = bRisen && lastActive.has_value() && index < *lastActive && _listActive[static_cast<size_t>( index )] == SW_FALSE;
            if ( bHigherPriorityRisen )
                bTriggered = true;
        }
        return bTriggered;
    }

    void BehaviorTreeRunner::finishNode( int32 index )
    {
        _listActive[static_cast<size_t>( index )]  = SW_FALSE;
        _listCursor[static_cast<size_t>( index )]  = 0;
        _listTimer[static_cast<size_t>( index )]   = 0.0f;
        _listCounter[static_cast<size_t>( index )] = 0;
    }

    void BehaviorTreeRunner::abortNode( int32 index )
    {
        if ( _listActive[static_cast<size_t>( index )] == SW_FALSE )
            return;
        const BehaviorNode& node = _pTree->getNode( index );
        for ( optional<int32> child = node._firstChild; child.has_value(); child = _pTree->getNode( *child )._nextSibling )
        {
            abortNode( *child );
        }
        if ( node._type == BehaviorNodeKind::Action && node._function != nullptr )
            (void)invokeTask( node._function, index, false, true ); // 뒷정리만 — 결과는 쓰지 않는다
        if ( node._type == BehaviorNodeKind::Action && node._action.isValid() )
        {
            _actionContext._bJustStarted = SW_FALSE;
            _actionContext._bAborted     = SW_TRUE;
            (void)node._action.invoke( _actionContext ); // 뒷정리만 — 결과는 쓰지 않는다
            _actionContext._bAborted = SW_FALSE;
        }
        if ( node._type == BehaviorNodeKind::SubTree )
        {
            BehaviorTreeRunner* pSlotRunner = findSlotRunner( node._key );
            if ( pSlotRunner != nullptr )
                pSlotRunner->reset();
        }
        if ( node._type == BehaviorNodeKind::MoveTo )
            stopOwnMove( index );
        finishNode( index );
    }

    optional<int32> BehaviorTreeRunner::findChild( const BehaviorNode& node, int32 order ) const
    {
        optional<int32> child = node._firstChild;
        for ( int32 skip = 0; skip < order && child.has_value(); ++skip )
        {
            child = _pTree->getNode( *child )._nextSibling;
        }
        return child;
    }

    ActionResult BehaviorTreeRunner::tickSequence( const BehaviorNode& node, int32& inoutCursor )
    {
        for ( optional<int32> child = findChild( node, inoutCursor ); child.has_value(); child = _pTree->getNode( *child )._nextSibling )
        {
            const ActionResult childStatus = tickNode( *child );
            if ( childStatus != ActionResult::Succeeded )
                return childStatus;
            ++inoutCursor;
        }
        return ActionResult::Succeeded;
    }

    ActionResult BehaviorTreeRunner::tickSelector( const BehaviorNode& node, int32& inoutCursor )
    {
        const int32     start = ( node._bReactive != SW_FALSE ) ? 0 : inoutCursor;
        optional<int32> child = findChild( node, start );
        for ( int32 order = start; child.has_value(); ++order, child = _pTree->getNode( *child )._nextSibling )
        {
            const ActionResult childStatus = tickNode( *child );
            if ( childStatus == ActionResult::Failed )
                continue;
            if ( order != inoutCursor )
            {
                const optional<int32> running = findChild( node, inoutCursor );
                if ( running.has_value() && running != *child )
                    abortNode( *running );
                inoutCursor = order;
            }
            return childStatus;
        }
        return ActionResult::Failed;
    }

    // 노드 종류마다 짧은 분기인 switch 디스패처라 더 나누지 않는다. 여러 자식을 도는 합성 노드는 tickSequence 와 tickSelector 로 나눴다.
    ActionResult BehaviorTreeRunner::tickNode( int32 index )
    {
        const BehaviorNode& node                  = _pTree->getNode( index );
        const bool          bFirst                = _listActive[static_cast<size_t>( index )] == SW_FALSE;
        _listActive[static_cast<size_t>( index )] = SW_TRUE;
        int32&       cursor                       = _listCursor[static_cast<size_t>( index )];
        float32&     timer                        = _listTimer[static_cast<size_t>( index )];
        ActionResult status                       = ActionResult::Failed;

        switch ( node._type )
        {
            case BehaviorNodeKind::Sequence:
            {
                status = tickSequence( node, cursor );
                break;
            }
            case BehaviorNodeKind::Selector:
            {
                status = tickSelector( node, cursor );
                break;
            }
            case BehaviorNodeKind::Inverter:
            {
                const ActionResult childStatus = tickNode( node._firstChild.value() );
                status                         = childStatus == ActionResult::Running ? ActionResult::Running
                                                                                      : ( childStatus == ActionResult::Succeeded ? ActionResult::Failed : ActionResult::Succeeded );
                break;
            }
            case BehaviorNodeKind::ForceSuccess:
            {
                status = tickNode( node._firstChild.value() ) == ActionResult::Running ? ActionResult::Running : ActionResult::Succeeded;
                break;
            }
            case BehaviorNodeKind::Repeat:
            {
                const ActionResult childStatus = tickNode( node._firstChild.value() );
                if ( childStatus != ActionResult::Succeeded )
                {
                    status = childStatus;
                    break;
                }
                int32& counter = _listCounter[static_cast<size_t>( index )];
                // 끝없는 반복(count 0)은 세지 않는다 — 세이브에서 읽은 수에 더해 int32 가 넘치지 않게 count 에서 멈춘다.
                if ( counter < node._count )
                    ++counter;
                // 한 틱에 한 번만 — 바로 끝나는 자식이 한 틱 안에서 끝없이 돌지 않게.
                status = ( node._count > 0 && counter >= node._count ) ? ActionResult::Succeeded : ActionResult::Running;
                break;
            }
            case BehaviorNodeKind::Cooldown:
            {
                float32& cooldownUntil = _listCooldownUntil[static_cast<size_t>( index )];
                if ( bFirst && _elapsedTime < cooldownUntil )
                {
                    status = ActionResult::Failed;
                    break;
                }
                status = tickNode( node._firstChild.value() );
                if ( status != ActionResult::Running )
                    cooldownUntil = _elapsedTime + node._durationSeconds.toSecondsFloat32();
                break;
            }
            case BehaviorNodeKind::TimeLimit:
            {
                timer += _context._deltaTime;
                if ( timer > node._durationSeconds.toSecondsFloat32() )
                {
                    abortNode( node._firstChild.value() );
                    status = ActionResult::Failed;
                    break;
                }
                status = tickNode( node._firstChild.value() );
                break;
            }
            case BehaviorNodeKind::BlackboardCondition:
            {
                const bool bCheck = bFirst || BehaviorTreeInternal::shouldAbortSelf( node._abortMode );
                if ( bCheck && BehaviorTree::evaluateCondition( node, _actionContext._world ) == false )
                {
                    if ( bFirst == false )
                        abortNode( node._firstChild.value() ); // 관찰 중단 Self — 조건이 깨졌다
                    status = ActionResult::Failed;
                    break;
                }
                status = tickNode( node._firstChild.value() );
                break;
            }
            case BehaviorNodeKind::Condition:
            {
                if ( node._function != nullptr )
                    status = invokeTask( node._function, index, true, false ) == ActionResult::Succeeded ? ActionResult::Succeeded : ActionResult::Failed;
                else
                    status = node._condition.evaluate( _actionContext._world ) ? ActionResult::Succeeded : ActionResult::Failed;
                break;
            }
            case BehaviorNodeKind::Action:
            {
                status = runAction( node, index, bFirst );
                if ( status == ActionResult::Running )
                    _activeLeaf = index;
                else if ( status == ActionResult::Succeeded )
                    _lastSucceededLeaf = index;
                break;
            }
            case BehaviorNodeKind::Wait:
            {
                timer += _context._deltaTime;
                status = timer >= node._durationSeconds.toSecondsFloat32() ? ActionResult::Succeeded : ActionResult::Running;
                if ( status == ActionResult::Running )
                    _activeLeaf = index;
                break;
            }
            case BehaviorNodeKind::MoveTo:
            {
                status = tickMoveTo( index, bFirst );
                if ( status == ActionResult::Running )
                    _activeLeaf = index;
                break;
            }
            case BehaviorNodeKind::SubTree:
            {
                BehaviorTreeRunner* pSlotRunner = findSlotRunner( node._key );
                if ( pSlotRunner == nullptr )
                {
                    // 빈 슬롯은 쓰는 쪽의 빠뜨림이다. 가지를 도는 내내 찍지 않게 한 번만 알린다(`_listLastCondition` 은 조건 노드만 쓴다).
                    if ( _listLastCondition[static_cast<size_t>( index )] == SW_FALSE )
                        SW_LOG_WARNING_ID( "BehaviorTree.SlotEmpty", "Behavior tree slot '%#' has no tree (BehaviorTreeRunner::setSlotTree)", node._key.c_str() );
                    _listLastCondition[static_cast<size_t>( index )] = SW_TRUE;
                    status                                           = ActionResult::Failed;
                    break;
                }
                pSlotRunner->_world           = _world;
                pSlotRunner->_context._pMover = _context._pMover;
                pSlotRunner->_pMoveSerial     = _pMoveSerial;
                status                        = pSlotRunner->tick( *_context._pBlackboard, _context._pOwner, _context._deltaTime );
                if ( status == ActionResult::Running )
                    _activeLeaf = index;
                break;
            }
        }

        if ( status != ActionResult::Running )
            finishNode( index );
        return status;
    }

    ActionResult BehaviorTreeRunner::runAction( const BehaviorNode& node, int32 index, bool bJustStarted )
    {
        if ( node._function != nullptr )
            return invokeTask( node._function, index, bJustStarted, false );
        _actionContext._bJustStarted = bJustStarted ? SW_TRUE : SW_FALSE;
        return node._action.invoke( _actionContext );
    }

    BehaviorTreeRunner* BehaviorTreeRunner::findSlotRunner( const hashed_string& slot )
    {
        for ( const SlotBinding& binding : _listSlot )
        {
            if ( binding._slot == slot )
                return binding._pRunner.get();
        }
        return nullptr;
    }

    void BehaviorTreeRunner::setSlotTree( const hashed_string& slot, const BehaviorTree* pTree )
    {
        for ( size_t index = 0; index < _listSlot.size(); ++index )
        {
            if ( _listSlot[index]._slot != slot )
                continue;
            _listSlot[index]._pRunner->reset(); // 도는 가지의 뒷정리
            if ( pTree != nullptr )
                _listSlot[index]._pRunner->initialize( pTree );
            else
                _listSlot.erase( _listSlot.begin() + static_cast<ptrdiff_t>( index ) );
            return;
        }
        if ( pTree == nullptr )
            return;
        SlotBinding binding;
        binding._slot    = slot;
        binding._pRunner = sw::make_unique<BehaviorTreeRunner>();
        binding._pRunner->initialize( pTree );
        _listSlot.push_back( std::move( binding ) );
    }

    ActionResult BehaviorTreeRunner::invokeTask( BehaviorTaskFunction function, int32 index, bool bJustStarted, bool bAborted )
    {
        BehaviorContext context = _context;
        context._nodeIndex      = index;
        context._bJustStarted   = bJustStarted ? SW_TRUE : SW_FALSE;
        context._bAborted       = bAborted ? SW_TRUE : SW_FALSE;
        return function( context );
    }

    void BehaviorTreeRunner::stopOwnMove( int32 index )
    {
        if ( _context._pMover != nullptr && _listMoveSerial[static_cast<size_t>( index )] == *_pMoveSerial )
            _context._pMover->stopMoving();
    }

    ActionResult BehaviorTreeRunner::tickMoveTo( int32 index, bool bFirst )
    {
        const BehaviorNode&    node   = _pTree->getNode( index );
        INavMover*             pMover = _context._pMover;
        const optional<float3> target = _context._pBlackboard->findPositionByName( node._key );
        if ( pMover == nullptr )
            return ActionResult::Failed;
        if ( target.has_value() == false )
        {
            // 도는 중에 목적지가 사라졌다. 트리만 실패로 넘어가면 몸은 옛 목적지로 계속 간다.
            if ( bFirst == false )
                stopOwnMove( index );
            return ActionResult::Failed;
        }
        const float3 destination = *target;
        float3&      issued      = _listMoveTarget[static_cast<size_t>( index )];
        const bool   bRepath     = bFirst || ( destination - issued ).getLength() > node._repathDistance;
        if ( bRepath )
        {
            issued                                        = destination;
            _listMoveSerial[static_cast<size_t>( index )] = ++*_pMoveSerial;
            if ( pMover->moveTo( destination ) == false )
                return ActionResult::Failed;
            // 요청이 다음 갱신에 풀리는 구현(내비메시 에이전트)이 있다 — 이번 틱의 상태는 옛 요청의 것이라 읽지 않는다.
            return ActionResult::Running;
        }
        switch ( pMover->getMoveStatus() )
        {
            case NavMoveStatus::Moving:
                return ActionResult::Running;
            case NavMoveStatus::Arrived:
                return ActionResult::Succeeded;
            case NavMoveStatus::Idle:   // 다른 것이 멈췄다
            case NavMoveStatus::Failed: // 길이 없다
                return ActionResult::Failed;
        }
        return ActionResult::Failed;
    }
} // namespace sw
