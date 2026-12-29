#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/DependencyGraph.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/MonotonicClock.h"

namespace sw
{
    namespace
    {
        /** @brief 이 스레드에서 초기화 중인 서브시스템 하나입니다(`SubsystemCollection::initializeAt` 의 스택 객체 — 안쪽 목록의 기동이 바깥 것을 가린다). */
        struct SubsystemInitializeFrame
        {
            SubsystemCollection*      _pCollection; ///< 초기화를 부른 목록
            uint32                    _index;       ///< 초기화 중인 자리
            const Subsystem*          _pUndeclared; ///< 의존 선언 없이 얻은 첫 서브시스템(없으면 nullptr)
            SubsystemInitializeFrame* _pOuter;      ///< 바깥 프레임(없으면 nullptr)
        };

        /** @brief 이름 · 의존 · 몸통 함수로 서는 단계입니다(`SubsystemCollection::addStep`). */
        class StepSubsystem final : public Subsystem
        {
        public:
            static constexpr MemoryTag kSubsystemMemoryTag = MemoryTag::EngineMisc; ///< 단계 객체 자체의 용도다. 시작이 할당하는 용도는 `addStep` 이 인스턴스에 붙인다

            StepSubsystem( const utf8* pName, span<const utf8* const> listDependency, Delegate<bool()> onStart, Delegate<void()> onStop, span<const utf8* const> listDependent )
                : _pName{ pName }
                , _listDependency{ listDependency }
                , _listDependent{ listDependent }
                , _onStart{ std::move( onStart ) }
                , _onStop{ std::move( onStop ) }
            {
            }

            SubsystemInitResult initializeSubsystem() override
            {
                const bool bStarted = _onStart.isBound() == false || _onStart();
                return bStarted ? SubsystemInitResult::Succeeded : SubsystemInitResult::Failed;
            }
            void shutdownSubsystem() override
            {
                if ( _onStop.isBound() )
                    _onStop();
            }
            const utf8*             getSubsystemName() const override { return _pName; }
            span<const utf8* const> getSubsystemDependencies() const override { return _listDependency; }
            span<const utf8* const> getSubsystemDependents() const override { return _listDependent; }

        private:
            const utf8*             _pName;
            span<const utf8* const> _listDependency;
            span<const utf8* const> _listDependent;
            Delegate<bool()>        _onStart;
            Delegate<void()>        _onStop;
        };

        /** @brief 이 스레드에서 초기화 중인 서브시스템(가장 안쪽)입니다. `initializeAt` 만 걸고 푼다. */
        thread_local SubsystemInitializeFrame* t_pInitializeFrame = nullptr;

        struct SubsystemCollectionInternal
        {
            /** @brief 이름의 노드 자리입니다. 없으면 비어 있습니다. 글자로 견준다(`string_view` 쪽 `==`, 포인터 견주기가 아니다). */
            [[nodiscard]] static optional<uint32> findNodeIndex( const vector<SubsystemNode>& listNode, string_view name )
            {
                return VectorUtil::findIndexBy<&SubsystemNode::_pName, uint32>( listNode, name );
            }

            /** @brief 의존 이름을 노드 자리로 풉니다. 모르는 이름이면 `Error::Type::NotFound`(대상 `A -> B`)입니다. */
            [[nodiscard]] static expected<void> resolveDependencies( const vector<SubsystemNode>& listNode, uint32 nodeIndex, vector<uint32>& outListDependency )
            {
                for ( const utf8* const pDependencyName : listNode[nodeIndex]._listDependency )
                {
                    const optional<uint32> dependencyIndex = findNodeIndex( listNode, pDependencyName );
                    if ( dependencyIndex.has_value() == false )
                    {
                        Error error{ Error::Type::NotFound, "Subsystem depends on an unknown subsystem", listNode[nodeIndex]._pName };
                        error.appendDetail( " -> " ).appendDetail( pDependencyName );
                        return unexpected( error );
                    }
                    outListDependency.push_back( *dependencyIndex );
                }
                return {};
            }

            /** @brief @p selfHost 의 호스트마다 @p dependencyHost 도 도는가 — 어느 호스트에서 도는 것이 그 호스트에 없는 것에 의존하면 false 입니다. */
            static bool isHostCovered( SubsystemHostMask selfHost, SubsystemHostMask dependencyHost )
            {
                return ( static_cast<uint8>( selfHost ) & static_cast<uint8>( ~static_cast<uint8>( dependencyHost ) ) ) == 0;
            }

            /** @brief 기동 · 재기동 실패 글을 씁니다. @p inoutError 에 서브시스템이 남긴 이유가 있으면 뒤에 붙입니다. */
            static void setFailureMessage( string& inoutError, string_view subsystemName, const utf8* pAction )
            {
                StringBuilder<constant::buffer::kMax512> errorBuilder;
                errorBuilder.appendFormat( "Subsystem '%#' failed to %#", subsystemName, pAction );
                if ( inoutError.empty() == false )
                    errorBuilder.appendFormat( ": %#", inoutError );
                inoutError = errorBuilder.toString();
            }
        };
    } // namespace

    SubsystemCollection::SubsystemCollection( const ISubsystemLocator* pParent )
        : _listOwned{}
        , _listOrder{}
        , _listDependency{}
        , _listAddedDependency{}
        , _listInitialized{}
        , _listStopped{}
        , _listInitTiming{}
        , _error{}
        , _listEntry{}
        , _listMounted{}
        , _pParent{ pParent }
        , _pShutdownOwnerName{ nullptr }
        , _pfnShutdownStep{ nullptr }
        , _bSorted{ SW_FALSE }
        , _bTimingEnabled{ SW_FALSE }
    {
    }

    SubsystemCollection::~SubsystemCollection()
    {
        destroyAll();
    }

    void SubsystemCollection::addInternal( const OwnedSubsystem& owned )
    {
        _listOwned.push_back( owned );
        _bSorted = SW_FALSE;
    }

    Subsystem& SubsystemCollection::addStep( const utf8* pName, MemoryTag memoryTag, span<const utf8* const> listDependency, Delegate<bool()> onStart, Delegate<void()> onStop,
                                             span<const utf8* const> listDependent )
    {
        const ScopedMemoryTag memoryScope{ StepSubsystem::kSubsystemMemoryTag };
        Subsystem&            step = add( make_unique<StepSubsystem>( pName, listDependency, std::move( onStart ), std::move( onStop ), listDependent ) );
        step._memoryTag            = memoryTag;
        return step;
    }

    void SubsystemCollection::addDependency( const Subsystem& dependent, const Subsystem& dependency )
    {
        const auto isOwned = [this]( const Subsystem& subsystem )
        { return ContainerUtil::containsIf( _listOwned, [&subsystem]( const OwnedSubsystem& owned )
          { return owned._pSubsystem == &subsystem; } ); };
        const bool bBothOwned = isOwned( dependent ) && isOwned( dependency );
        if ( &dependent == &dependency || bBothOwned == false )
            ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE );
        _listAddedDependency.push_back( AddedDependency{ &dependent, &dependency } );
        _bSorted = SW_FALSE;
    }

    bool SubsystemCollection::sort()
    {
        _bSorted = SW_TRUE;
        _error.clear();
        _listOrder.clear();
        _listDependency.clear();

        // 적은 간선(`addDependency`)은 선언한 의존 이름에 합친다. 정렬 · 순환 · 호스트 판정은 선언한 의존과 같은 길을 지난다.
        vector<vector<const utf8*>> listMergedDependency( _listOwned.size() );
        for ( const AddedDependency& added : _listAddedDependency )
        {
            const OwnedSubsystem* const pDependent = VectorUtil::findIf( _listOwned, [&added]( const OwnedSubsystem& owned )
            { return owned._pSubsystem == added._pDependent; } );
            vector<const utf8*>&        listName   = listMergedDependency[static_cast<size_t>( pDependent - _listOwned.data() )]; // 적을 때 소유를 확인했다
            if ( listName.empty() )
            {
                for ( const utf8* const pName : added._pDependent->getSubsystemDependencies() )
                {
                    listName.push_back( pName );
                }
            }
            const string_view dependencyName{ added._pDependency->getSubsystemName() };
            if ( ContainerUtil::containsIf( listName, [dependencyName]( const utf8* pName )
            { return string_view{ pName } == dependencyName; } ) == false )
                listName.push_back( added._pDependency->getSubsystemName() );
        }
        vector<SubsystemNode> listNode;
        listNode.reserve( _listOwned.size() );
        for ( uint32 index = 0; index < static_cast<uint32>( _listOwned.size() ); ++index )
        {
            const Subsystem&              subsystem      = *_listOwned[index]._pSubsystem;
            const vector<const utf8*>&    listMerged     = listMergedDependency[index];
            const span<const utf8* const> listDependency = listMerged.empty() ? subsystem.getSubsystemDependencies() : span<const utf8* const>{ listMerged.data(), listMerged.size() };
            listNode.push_back( { subsystem.getSubsystemName(), listDependency, subsystem.getSubsystemDependents() } );
        }
        expected<SubsystemGraph> result = computeGraph( listNode );
        if ( result.has_value() == false )
        {
            _error = StringUtil::toString( result.error() );
            return false;
        }
        SubsystemGraph graph = std::move( result ).value();

        // 서브시스템이 도는 호스트마다 그 의존도 돌아야 한다(서버에서 도는 것이 클라이언트 전용에 기대면 서버 기동이 빈 자리를 본다).
        for ( uint32 index = 0; index < static_cast<uint32>( _listOwned.size() ); ++index )
        {
            const SubsystemHostMask selfHost = _listOwned[index]._pSubsystem->getSubsystemHost();
            for ( const uint32 dependencyIndex : graph._listDependency[index] )
            {
                if ( SubsystemCollectionInternal::isHostCovered( selfHost, _listOwned[dependencyIndex]._pSubsystem->getSubsystemHost() ) )
                    continue;
                StringBuilder<constant::buffer::kMax256> errorBuilder;
                errorBuilder.appendFormat( "Subsystem '%#' runs on a host where its dependency '%#' does not", listNode[index]._pName, listNode[dependencyIndex]._pName );
                _error = errorBuilder.toString();
                return false;
            }
        }
        _listOrder      = std::move( graph._listOrder );
        _listDependency = std::move( graph._listDependency );
        return true;
    }

    SubsystemInitResult SubsystemCollection::initializeUnderMemoryTag( Subsystem& subsystem )
    {
        const ScopedMemoryTag subsystemMemoryTag{ subsystem.getSubsystemMemoryTag() };
        return subsystem.initializeSubsystem();
    }

    SubsystemInitResult SubsystemCollection::initializeAt( uint32 index )
    {
        Subsystem&               subsystem = *_listOwned[index]._pSubsystem;
        SubsystemInitializeFrame frame{ this, index, nullptr, t_pInitializeFrame };
        t_pInitializeFrame               = &frame;
        const SubsystemInitResult result = initializeUnderMemoryTag( subsystem );
        t_pInitializeFrame               = frame._pOuter;
        if ( frame._pUndeclared == nullptr )
            return result;
        // 의존 선언 없이 같은 목록의 서브시스템을 얻었다 — 선 것은 내리고 기동을 멈춘다(부른 쪽이 앞에 "failed to initialize" 를 붙인다).
        if ( result != SubsystemInitResult::Failed )
        {
            subsystem.stopSubsystem();
            subsystem.shutdownSubsystem();
        }
        StringBuilder<constant::buffer::kMax256> errorBuilder;
        errorBuilder.appendFormat( "looked up '%#' without declaring it as a dependency", frame._pUndeclared->getSubsystemName() );
        _error = errorBuilder.toString();
        return SubsystemInitResult::Failed;
    }

    vector<uint8> SubsystemCollection::computeDependentFlags( uint32 dependencyIndex ) const
    {
        // 위상 순서로 훑으며 의존을 따라 표시한다 — 의존이 늘 먼저 오므로 한 번에 닫힌다(간접 의존 포함).
        vector<uint8> listDependent( _listOwned.size(), SW_FALSE );
        for ( const uint32 index : _listOrder )
        {
            for ( const uint32 next : _listDependency[index] )
            {
                if ( next == dependencyIndex || listDependent[next] == SW_TRUE )
                    listDependent[index] = SW_TRUE;
            }
        }
        return listDependent;
    }

    SubsystemCollection::ScopedHostedCommandlet::ScopedHostedCommandlet()
        : _pSaved{ t_pInitializeFrame }
    {
        t_pInitializeFrame = nullptr;
    }

    SubsystemCollection::ScopedHostedCommandlet::~ScopedHostedCommandlet()
    {
        t_pInitializeFrame = static_cast<SubsystemInitializeFrame*>( _pSaved );
    }

    void SubsystemCollection::recordInitializeLookup( const Subsystem& target )
    {
        SubsystemInitializeFrame* const pFrame = t_pInitializeFrame;
        if ( pFrame == nullptr || pFrame->_pUndeclared != nullptr )
            return;
        const SubsystemCollection& collection = *pFrame->_pCollection;
        for ( uint32 targetIndex = 0; targetIndex < static_cast<uint32>( collection._listOwned.size() ); ++targetIndex )
        {
            if ( collection._listOwned[targetIndex]._pSubsystem != &target )
                continue;
            if ( targetIndex != pFrame->_index && collection.computeDependentFlags( targetIndex )[pFrame->_index] == SW_FALSE )
                pFrame->_pUndeclared = &target;
            return;
        }
    }

    bool SubsystemCollection::initializeAll( SubsystemHostMask host )
    {
        _listInitialized.clear();
        _listStopped.clear();
        _listInitTiming.clear();
        if ( _bSorted == false )
            (void)sort(); // 오류는 바로 아래에서 돌려준다
        if ( _error.empty() == false )
            return false;

        // 건너뛴 것(그리고 `SkipDependents` 를 돌려준 것)을 표시한다. 위상 순서로 돌므로 의존을 먼저 본다.
        vector<uint8> listBlocked( _listOwned.size(), SW_FALSE );
        for ( const uint32 index : _listOrder )
        {
            // 이 호스트의 것이 아니면 돌리지 않는다. 그에 의존하는 것도 같은 호스트뿐이다(정렬의 호스트 검사).
            if ( Subsystem::overlapsHostMask( _listOwned[index]._pSubsystem->getSubsystemHost(), host ) == false )
            {
                listBlocked[index] = SW_TRUE;
                continue;
            }
            bool bBlocked = false;
            for ( const uint32 dependencyIndex : _listDependency[index] )
            {
                if ( listBlocked[dependencyIndex] == SW_TRUE )
                    bBlocked = true;
            }
            if ( bBlocked )
            {
                listBlocked[index] = SW_TRUE;
                continue;
            }

            const MonotonicNanoseconds start  = _bTimingEnabled ? MonotonicClock::now() : MonotonicNanoseconds{};
            const SubsystemInitResult  result = initializeAt( index );
            if ( _bTimingEnabled )
                _listInitTiming.push_back( { _listOwned[index]._pSubsystem->getSubsystemName(), ( MonotonicClock::now() - start ).toMicroseconds() } );
            if ( result == SubsystemInitResult::Failed )
            {
                SubsystemCollectionInternal::setFailureMessage( _error, _listOwned[index]._pSubsystem->getSubsystemName(), "initialize" );
                return false;
            }
            _listInitialized.push_back( index );
            if ( result == SubsystemInitResult::SkipDependents )
                listBlocked[index] = SW_TRUE;
        }
        return true;
    }

    void SubsystemCollection::shutdownAll()
    {
        destroyMountedScopes();
        shutdownOwned();
    }

    void SubsystemCollection::shutdownOwned()
    {
        // 모두를 멈춘 뒤에 놓는다 — 한 서브시스템이 비우는 남은 일(완료 콜백)이 먼저 놓인 다른 서브시스템을 부르지 않게.
        for ( size_t order = _listInitialized.size(); order > 0; --order )
        {
            Subsystem* const pSubsystem = _listOwned[_listInitialized[order - 1]]._pSubsystem;
            pSubsystem->stopSubsystem();
            if ( _pfnShutdownStep != nullptr )
            {
                StringBuilder<constant::buffer::kMax128> stepName;
                stepName.append( pSubsystem->getSubsystemName() ).append( " stop" );
                _pfnShutdownStep( _pShutdownOwnerName, stepName.c_str() );
            }
        }
        while ( _listInitialized.empty() == false )
        {
            Subsystem* const pSubsystem = _listOwned[_listInitialized.back()]._pSubsystem;
            _listInitialized.pop_back();
            pSubsystem->shutdownSubsystem();
            if ( _pfnShutdownStep != nullptr )
                _pfnShutdownStep( _pShutdownOwnerName, pSubsystem->getSubsystemName() );
        }
    }

    void SubsystemCollection::destroyAll()
    {
        destroyMountedScopes();
        // 조회 칸을 먼저 지운다. 소멸자가 같은 컬렉션을 조회해도 지워지는 서브시스템을 돌려주지 않는다.
        VectorUtil::removeIf( _listEntry, []( const Entry& entry )
        { return entry._pOwner != nullptr; } );
        // 빌린 칸까지 모두 빠졌으면 저장소도 놓는다(아래 목록과 같은 이유: 기동 뒤에 자란 칸이 종료 누수 보고에 남지 않게).
        if ( _listEntry.empty() )
            _listEntry.shrink_to_fit();
        // 소멸은 늘 종료 뒤다. 종료하지 않은 것이 남았으면 여기서 먼저 내린다.
        shutdownOwned();
        _listStopped.clear();
        // 초기화 순서의 역순으로 모두 지운다. 정렬이 안 됐으면(오류) 추가의 역순으로라도 지운다 — 소유한 객체는 기동이 어디서 멈췄든 놓아야 한다.
        const bool bOrderComputed = _bSorted && _listOrder.size() == _listOwned.size();
        for ( size_t order = _listOwned.size(); order > 0; --order )
        {
            OwnedSubsystem& owned = _listOwned[bOrderComputed ? _listOrder[order - 1] : static_cast<uint32>( order - 1 )];
            owned._pDestroy( owned._pSubsystem );
            owned._pSubsystem = nullptr;
        }
        // 저장소까지 놓는다. 범위 객체는 호스트 멤버라 소멸이 엔진의 종료 누수 보고보다 늦을 수 있다 — 기동 뒤에 자란 목록(부품 · 다시 세운 순서)이
        // 그때까지 살아 있으면 보고에 "늘었다" 로 남는다.
        _listOwned.clear();
        _listOwned.shrink_to_fit();
        _listOrder.clear();
        _listOrder.shrink_to_fit();
        _listDependency.clear();
        _listDependency.shrink_to_fit();
        _listAddedDependency.clear();
        _listAddedDependency.shrink_to_fit();
        _listInitialized.shrink_to_fit(); // `shutdownAll` 이 비웠다
        _listStopped.shrink_to_fit();
        _listInitTiming.clear();
        _listInitTiming.shrink_to_fit();
        _bSorted = SW_FALSE;
    }

    void SubsystemCollection::shutdownDependents( const Subsystem& subsystem )
    {
        // 소유하지 않은 서브시스템이면 자리가 목록 끝이라 아무 의존과도 맞지 않아 내릴 것이 없다.
        uint32 subsystemIndex = 0;
        while ( subsystemIndex < static_cast<uint32>( _listOwned.size() ) && _listOwned[subsystemIndex]._pSubsystem != &subsystem )
        {
            ++subsystemIndex;
        }
        const vector<uint8> listDependent = computeDependentFlags( subsystemIndex );

        // 내릴 것을 초기화 순서로 나누고, `shutdownAll` 과 같이 역순으로 모두 멈춘 뒤 역순으로 모두 종료한다.
        vector<uint32> listStopped;
        vector<uint32> listRemaining;
        for ( const uint32 index : _listInitialized )
        {
            ( listDependent[index] == SW_TRUE ? listStopped : listRemaining ).push_back( index );
        }
        for ( size_t order = listStopped.size(); order > 0; --order )
        {
            _listOwned[listStopped[order - 1]]._pSubsystem->stopSubsystem();
        }
        for ( size_t order = listStopped.size(); order > 0; --order )
        {
            _listOwned[listStopped[order - 1]]._pSubsystem->shutdownSubsystem();
        }
        _listInitialized = std::move( listRemaining );
        _listStopped     = std::move( listStopped );
    }

    bool SubsystemCollection::restartStopped()
    {
        vector<uint32> listStopped = std::move( _listStopped );
        _listStopped.clear();
        bool bRestarted = true;
        for ( const uint32 index : listStopped )
        {
            if ( initializeAt( index ) == SubsystemInitResult::Failed )
            {
                SubsystemCollectionInternal::setFailureMessage( _error, _listOwned[index]._pSubsystem->getSubsystemName(), "restart" );
                bRestarted = false;
                break;
            }
            _listInitialized.push_back( index );
        }
        // 종료가 역순으로 돌도록 초기화한 것을 초기화 순서로 되돌린다(다시 세운 것은 끝에 붙었다).
        vector<uint32> listOrdered;
        listOrdered.reserve( _listInitialized.size() );
        for ( const uint32 orderIndex : _listOrder )
        {
            for ( const uint32 initializedIndex : _listInitialized )
            {
                if ( initializedIndex == orderIndex )
                {
                    listOrdered.push_back( orderIndex );
                    break;
                }
            }
        }
        _listInitialized = std::move( listOrdered );
        return bRestarted;
    }

    expected<SubsystemGraph> SubsystemCollection::computeGraph( const vector<SubsystemNode>& listNode )
    {
        const uint32   nodeCount = static_cast<uint32>( listNode.size() );
        SubsystemGraph subsystemGraph{};
        subsystemGraph._listDependency.resize( nodeCount );

        for ( uint32 nodeIndex = 0; nodeIndex < nodeCount; ++nodeIndex )
        {
            if ( SubsystemCollectionInternal::findNodeIndex( listNode, listNode[nodeIndex]._pName ) != nodeIndex )
                return unexpected( Error{ Error::Type::AlreadyExists, "Subsystem is declared twice", listNode[nodeIndex]._pName } );
            expected<void> resolved = SubsystemCollectionInternal::resolveDependencies( listNode, nodeIndex, subsystemGraph._listDependency[nodeIndex] );
            if ( resolved.has_value() == false )
                return unexpected( std::move( resolved ).error() );
        }
        // 역방향 의존: 노드가 적은 뒤에 설 이름은 그 이름의 의존이 된다. 이 목록에 없는 이름은 건너뛴다(그 호스트에 없는 서브시스템).
        for ( uint32 nodeIndex = 0; nodeIndex < nodeCount; ++nodeIndex )
        {
            for ( const utf8* const pDependentName : listNode[nodeIndex]._listDependent )
            {
                const optional<uint32> dependentIndex = SubsystemCollectionInternal::findNodeIndex( listNode, pDependentName );
                if ( dependentIndex.has_value() == false )
                    continue;
                vector<uint32>& listDependency = subsystemGraph._listDependency[*dependentIndex];
                VectorUtil::addUnique( listDependency, nodeIndex );
            }
        }

        // 남은 의존이 0 인 노드 중 이름이 가장 앞인 것을 고른다(`DependencyGraph::sortByName` — 모듈 적재 순서와 같은 규칙). 목록 순서를 보지 않으므로
        // 순서는 의존만이 정한다 — 추가한 순서는 뜻이 없다.
        vector<string_view> listName;
        listName.reserve( nodeCount );
        DependencyGraph graph{ nodeCount };
        for ( uint32 nodeIndex = 0; nodeIndex < nodeCount; ++nodeIndex )
        {
            listName.push_back( listNode[nodeIndex]._pName );
            for ( const uint32 dependency : subsystemGraph._listDependency[nodeIndex] )
            {
                graph.addDependency( nodeIndex, dependency );
            }
        }
        DependencyGraph::Order order = graph.sortByName( listName );
        if ( order.isSorted() == false )
        {
            // 남은 노드는 모두 서로를 기다린다 — 순환(이나 순환에 매달린 노드)이다.
            Error error{ Error::Type::Cycle, "Subsystems in or behind a dependency cycle" };
            for ( const uint32 nodeIndex : order._listUnsorted )
            {
                error.appendDetail( error.detail().empty() ? "" : " " ).appendDetail( listNode[nodeIndex]._pName );
            }
            return unexpected( error );
        }
        subsystemGraph._listOrder = std::move( order._listOrder );
        return subsystemGraph;
    }

    void SubsystemCollection::destroyMountedScopes()
    {
        // 자식 서브시스템은 이 컬렉션을 부모로 찾으므로, 이 컬렉션의 서브시스템보다 먼저 내려가야 한다. 매단 역순이다.
        while ( _listMounted.empty() == false )
        {
            unique_ptr<SubsystemCollection> child = std::move( _listMounted.back()._scope );
            _listMounted.pop_back();
            child.reset();
        }
        _listMounted.shrink_to_fit();
    }

    void* SubsystemCollection::findInScope( uint64 typeHash ) const
    {
        const Entry* pEntry = findOwnEntry( typeHash );
        if ( pEntry != nullptr )
            return resolveEntry( *pEntry );
        return findInMounted( typeHash );
    }

    void* SubsystemCollection::findInMounted( uint64 typeHash ) const
    {
        // 매단 자식이 공개한 칸을 매단 순서로 본다(자식끼리 같은 타입을 공개하면 먼저 매단 쪽이 이긴다).
        for ( const ScopedMount& mounted : _listMounted )
        {
            void* const pPublished = mounted._scope->findPublished( typeHash );
            if ( pPublished != nullptr )
                return pPublished;
        }
        return nullptr;
    }

    void* SubsystemCollection::findHostModuleVisibleInScope( uint64 typeHash ) const
    {
        const Entry* pEntry = findOwnEntry( typeHash );
        if ( pEntry != nullptr )
            return pEntry->_moduleVisibility == SubsystemModuleVisibility::HostModules ? resolveEntry( *pEntry ) : nullptr;
        // 매단 자식(모듈 서브시스템)의 선언한 칸. 공개(`publish`)와 따로 선언 하나로 보인다
        for ( const ScopedMount& mounted : _listMounted )
        {
            void* const pVisible = mounted._scope->findHostModuleVisibleInScope( typeHash );
            if ( pVisible != nullptr )
                return pVisible;
        }
        return nullptr;
    }

    void SubsystemCollection::collectInitializedSubsystems( vector<Subsystem*>& outListSubsystem ) const
    {
        for ( const uint32 index : _listInitialized )
        {
            outListSubsystem.push_back( _listOwned[index]._pSubsystem );
        }
        for ( const ScopedMount& mounted : _listMounted )
        {
            mounted._scope->collectInitializedSubsystems( outListSubsystem );
        }
    }

    Subsystem* SubsystemCollection::findInitializedByName( string_view name ) const
    {
        for ( const uint32 index : _listInitialized )
        {
            if ( name == _listOwned[index]._pSubsystem->getSubsystemName() )
                return _listOwned[index]._pSubsystem;
        }
        for ( const ScopedMount& mounted : _listMounted )
        {
            if ( Subsystem* const pSubsystem = mounted._scope->findInitializedByName( name ) )
                return pSubsystem;
        }
        return nullptr;
    }

    const SubsystemCollection::Entry* SubsystemCollection::findOwnEntry( uint64 typeHash ) const
    {
        return VectorUtil::findBy<&Entry::_typeHash>( _listEntry, typeHash );
    }

    void* SubsystemCollection::findPublished( uint64 typeHash ) const
    {
        const Entry* pEntry = findOwnEntry( typeHash );
        if ( pEntry != nullptr )
            return pEntry->_bPublished ? resolveEntry( *pEntry ) : nullptr;
        return findInMounted( typeHash );
    }

    bool SubsystemCollection::registerEntry( uint64 typeHash, void* pObject, Subsystem* pOwner, SubsystemModuleVisibility moduleVisibility )
    {
        // 겹침은 이 컬렉션 자신의 칸만 본다. 자식이 공개한 같은 타입이 있어도 이 컬렉션은 제 것을 걸 수 있다(이 컬렉션의 칸이 이긴다).
        if ( findOwnEntry( typeHash ) != nullptr )
            return false;
        Entry entry{ typeHash, pObject, pOwner };
        entry._moduleVisibility = moduleVisibility;
        _listEntry.push_back( entry );
        return true;
    }

    bool SubsystemCollection::publishEntry( uint64 typeHash, void* pObject, Subsystem* pOwner )
    {
        Entry* const pEntry = VectorUtil::findBy<&Entry::_typeHash>( _listEntry, typeHash );
        if ( pEntry != nullptr )
        {
            if ( pEntry->_pObject != pObject )
                return false;
            pEntry->_bPublished = true;
            return true;
        }
        Entry entry{ typeHash, pObject, pOwner };
        entry._bPublished = true;
        _listEntry.push_back( entry );
        return true;
    }

    SubsystemCollection& SubsystemCollection::mountChildScope( string_view name )
    {
        if ( SubsystemCollection* const pFound = findChildScope( name ) )
            return *pFound;
        _listMounted.push_back( ScopedMount{ string{ name }, make_unique<SubsystemCollection>( this ) } );
        return *_listMounted.back()._scope;
    }

    void SubsystemCollection::unmountChildScope( string_view name )
    {
        // 목록에서 먼저 빼고, 꺼낸 임시 값은 이 줄 끝에서 지워진다. 자식 서브시스템의 소멸자가 이 컬렉션을 조회해도 지워지는 자식의 칸을 돌려주지 않는다.
        (void)VectorUtil::extractBy<&ScopedMount::_name>( _listMounted, name );
    }

    SubsystemCollection* SubsystemCollection::findChildScope( string_view name ) const
    {
        const ScopedMount* pMounted = VectorUtil::findBy<&ScopedMount::_name>( _listMounted, name );
        return pMounted != nullptr ? pMounted->_scope.get() : nullptr;
    }

    void SubsystemCollection::collectBoundTypes( vector<uint64>& outListTypeHash ) const
    {
        outListTypeHash.clear();
        for ( const Entry& entry : _listEntry )
        {
            outListTypeHash.push_back( entry._typeHash );
        }
    }

    void SubsystemCollection::unregisterBorrowedEntry( uint64 typeHash )
    {
        for ( size_t index = 0; index < _listEntry.size(); ++index )
        {
            if ( _listEntry[index]._typeHash == typeHash && _listEntry[index]._pOwner == nullptr )
            {
                VectorUtil::removeAt( _listEntry, index );
                return;
            }
        }
    }

    Subsystem* SubsystemCollection::findOwner( uint64 typeHash ) const
    {
        const Entry* pEntry = findOwnEntry( typeHash );
        return pEntry != nullptr ? pEntry->_pOwner : nullptr;
    }

    void* SubsystemCollection::resolveEntry( const Entry& entry )
    {
        if ( entry._pOwner != nullptr )
            recordInitializeLookup( *entry._pOwner );
        return entry._pObject;
    }
} // namespace sw
