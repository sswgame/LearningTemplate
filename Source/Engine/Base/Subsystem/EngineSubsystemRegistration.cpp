#include "pch.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/EngineConstants.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::engine
{
    namespace
    {
        struct EngineSubsystemRegistrationInternal
        {
            /** @brief @p pScope 부터 상위로 올라가며 @p typeHash 를 찾습니다(`findSubsystemFrom` 의 해시 판). */
            static void* findInScopeChain( const ISubsystemLocator* pScope, uint64 typeHash )
            {
                for ( ; pScope != nullptr; pScope = pScope->getParentScope() )
                {
                    void* const pFound = pScope->findInScope( typeHash );
                    if ( pFound != nullptr )
                        return pFound;
                }
                return nullptr;
            }

            /** @brief @p pScope 부터 상위로 올라가며 @p typeHash 를 처음 찾은 범위의 소유 서브시스템입니다(`findInScopeChain` 과 같은 범위 — 빌려 건 칸이면 nullptr). */
            static const Subsystem* findOwner( const ISubsystemLocator* pScope, uint64 typeHash )
            {
                for ( ; pScope != nullptr; pScope = pScope->getParentScope() )
                {
                    if ( pScope->findInScope( typeHash ) != nullptr )
                        return pScope->findOwnerInScope( typeHash );
                }
                return nullptr;
            }

            /** @brief 이름 순으로 앞인지입니다(링크 순서와 무관하게 결정적인 보고 · 공장 순서). */
            static bool isNameBefore( const utf8* pLeft, const utf8* pRight ) { return string_view{ pLeft } < string_view{ pRight }; }
        };
    } // namespace

    /**
     * @class EngineSubsystemPhaseState
     * @brief 단계 하나를 짓는 동안의 공장 상태입니다. 공장마다 아직 · 도는 중 · 끝을 들고, 받은 서브시스템의 주인을 모아 공장이 끝나면 수명 의존으로 적는다.
     */
    class EngineSubsystemPhaseState
    {
    public:
        EngineSubsystemPhaseState( const EngineRegistrationList::FactoryTable& list, EngineSubsystemPhase stage, vector<const EngineSubsystemRegistration*> listRecord, SubsystemCollection& scope,
                                   EngineSubsystemFactoryContext& build )
            : _list{ list }
            , _stage{ stage }
            , _listRecord{ std::move( listRecord ) }
            , _listRun{}
            , _listClaimed{}
            , _scope{ scope }
            , _build{ build }
        {
            _listRun.resize( _listRecord.size() );
        }

        /** @brief 아직 돌지 않은 공장을 이름 순으로 모두 돌립니다. */
        void runAll()
        {
            for ( uint32 recordIndex = 0; recordIndex < static_cast<uint32>( _listRecord.size() ); ++recordIndex )
            {
                if ( _listRun[recordIndex]._state == RunState::Idle )
                    runFactory( recordIndex );
            }
        }

        /** @brief 공장 @p recordIndex 가 받는 타입의 판정입니다(`ScopedEngineSubsystemFactory::get`). 같은 단계의 공장이면 먼저 돌리고 받은 주인을 적는다. */
        expected<void> resolve( uint32 recordIndex, uint64 typeHash, uint64 lookupHash )
        {
            const EngineSubsystemRegistration& record  = *_listRecord[recordIndex];
            const EngineSubsystemRegistration* pTarget = _list.findSubsystemRegistration( typeHash );
            if ( pTarget == nullptr )
            {
                // 등록이 없는 타입은 앞 단계 · 코어 범위가 건 것만 받는다. 같은 단계의 공장이 건 것은 그 공장이 먼저 돌았을 때만 보여 순서가 우연에 기댄다.
                // const 로 받으면 const 를 떼고 건 칸도 본다 — 받기(`getSubsystemFrom` → `findInLocator`)가 그렇게 찾는다.
                const bool bInStage = _scope.findInScope( lookupHash ) != nullptr || _scope.findInScope( typeHash ) != nullptr;
                if ( bInStage )
                    return unexpected( Error{ Error::Type::NotFound, "엔진 서브시스템 공장이 같은 단계의 다른 공장이 등록 없이 건 타입을 받는다 - 등록한 타입을 받는다", record._pTypeName } );
                const bool bInParent = EngineSubsystemRegistrationInternal::findInScopeChain( _scope.getParentScope(), lookupHash ) != nullptr ||
                                       EngineSubsystemRegistrationInternal::findInScopeChain( _scope.getParentScope(), typeHash ) != nullptr;
                if ( bInParent == false )
                    return unexpected( Error{ Error::Type::NotFound, "엔진 서브시스템 공장이 등록도 없고 앞 단계에도 없는 타입을 받는다", record._pTypeName } );
                return {};
            }
            // 이 호스트에서 만들지 않는 타입(목록에서 걸러졌다)을 받으면 "제가 넣은 것" 으로 넘어가지 않고 받는 자리에서 멈춘다.
            if ( Subsystem::overlapsHostMask( pTarget->_host, _build._host ) == false )
                return unexpected( Error{ Error::Type::NotFound, "엔진 서브시스템 공장이 이 호스트에서 만들지 않는 타입을 받는다", record._pTypeName }.appendDetail( " <- " ).appendDetail( pTarget->_pTypeName ) );
            if ( pTarget->_stage != _stage )
            {
                if ( pTarget->_stage < _stage )
                    return {}; // 앞 단계 범위는 이 범위보다 먼저 서고 늦게 내린다
                return unexpected( Error{ Error::Type::InvalidArgument, "엔진 서브시스템 공장이 더 늦은 단계에서 만드는 타입을 받는다", record._pTypeName }
                                       .appendDetail( " <- " )
                                       .appendDetail( pTarget->_pTypeName ) );
            }
            const optional<uint32> targetIndex = VectorUtil::findIndex<uint32>( _listRecord, pTarget );
            if ( targetIndex.has_value() == false || *targetIndex == recordIndex )
                return {}; // 제가 넣은 것을 다시 받는다
            if ( _listRun[*targetIndex]._state == RunState::Running )
                return unexpected( Error{ Error::Type::Cycle, "엔진 서브시스템 공장이 서로를 받는다", record._pTypeName }.appendDetail( " <- " ).appendDetail( pTarget->_pTypeName ) );
            if ( _listRun[*targetIndex]._state == RunState::Idle )
                runFactory( *targetIndex );
            const Subsystem* pOwner = _scope.findOwnerInScope( lookupHash );
            if ( pOwner == nullptr )
                pOwner = _scope.findOwnerInScope( typeHash );
            if ( pOwner != nullptr )
                VectorUtil::addUnique( _listRun[recordIndex]._listDependency, pOwner );
            return {};
        }

    private:
        /** @brief 공장 하나의 상태입니다. */
        struct FactoryRun
        {
            RunState                 _state{ RunState::Idle };
            vector<const Subsystem*> _listDependency{}; ///< 받은 서브시스템의 주인(이 공장이 만든 서브시스템이 기댄다)
        };

        /** @brief 공장 @p recordIndex 를 돌리고, 그 공장이 더한 서브시스템을 받은 주인들에 기대게 적습니다. */
        void runFactory( uint32 recordIndex )
        {
            const EngineSubsystemRegistration& record     = *_listRecord[recordIndex];
            const uint32                       countStart = _scope.getSubsystemCount();
            _listRun[recordIndex]._state                  = RunState::Running;
            {
                ScopedEngineSubsystemFactory factoryScope{ *this, _scope, recordIndex };
                const ScopedMemoryTag        factoryMemoryTag{ record._memoryTag }; // 공장 본문(형식 밖 객체 · 노출 칸)도 그 서브시스템의 용도로 센다 — 공장이 태그를 적지 않는다
                record._pfnFactory( factoryScope, _build );
            }
            // 이 공장 안에서 먼저 돈 공장은 제 몫을 이미 가져갔다. 남은 자리가 이 공장의 것이다.
            const uint32 countEnd = _scope.getSubsystemCount();
            _listClaimed.resize( countEnd, SW_FALSE );
            for ( uint32 index = countStart; index < countEnd; ++index )
            {
                if ( _listClaimed[index] == SW_TRUE )
                    continue;
                _listClaimed[index]             = SW_TRUE;
                const Subsystem& builtSubsystem = _scope.getSubsystem( index );
                for ( const Subsystem* const pDependency : _listRun[recordIndex]._listDependency )
                {
                    if ( pDependency != &builtSubsystem )
                        _scope.addDependency( builtSubsystem, *pDependency );
                }
            }
            _listRun[recordIndex]._state = RunState::Succeeded;
        }

    private:
        const EngineRegistrationList::FactoryTable& _list;        ///< 다른 단계의 등록을 찾는 목록
        EngineSubsystemPhase                        _stage;       ///< 짓는 단계
        vector<const EngineSubsystemRegistration*>  _listRecord;  ///< 이 단계의 등록(이름 순)
        vector<FactoryRun>                          _listRun;     ///< 등록마다 공장 상태
        vector<uint8>                               _listClaimed; ///< 범위의 서브시스템 자리마다 이미 어느 공장의 것으로 셌는지
        SubsystemCollection&                        _scope;       ///< 넣는 범위
        EngineSubsystemFactoryContext&              _build;       ///< 공장이 받는 값
    };

    EngineSubsystemSlotRegistration::EngineSubsystemSlotRegistration( RegistrationChain<const EngineSubsystemSlotRegistration>& chain, const utf8* pTypeName, uint64 typeHash, SubsystemSlot& slot, bool ( *pfnRegisterBorrowed )( SubsystemCollection&, void* ),
                                                                      Requirement requirement, SubsystemVisibility visibility ) noexcept
        : _pTypeName{ pTypeName }
        , _typeHash{ typeHash }
        , _pSlot{ &slot }
        , _pfnRegisterBorrowed{ pfnRegisterBorrowed }
        , _requirement{ requirement }
        , _visibility{ visibility }
        , _pNext{ chain.pushFront( this ) }
    {
    }

    EngineSubsystemRegistration::EngineSubsystemRegistration( RegistrationChain<const EngineSubsystemRegistration>& chain, const utf8* pTypeName, uint64 typeHash, EngineSubsystemPhase stage, EngineSubsystemFactory pfnFactory, MemoryTag memoryTag,
                                                              SubsystemHostMask host ) noexcept
        : _pTypeName{ pTypeName }
        , _typeHash{ typeHash }
        , _stage{ stage }
        , _pfnFactory{ pfnFactory }
        , _memoryTag{ memoryTag }
        , _host{ host }
        , _pNext{ chain.pushFront( this ) }
    {
    }

    SW_DEFINE_REGISTRATION_CHAIN( EngineSubsystemSlotRegistration::getChain, const EngineSubsystemSlotRegistration )
    SW_DEFINE_REGISTRATION_CHAIN( EngineSubsystemRegistration::getChain, const EngineSubsystemRegistration )

    ScopedEngineSubsystemFactory::ScopedEngineSubsystemFactory( EngineSubsystemPhaseState& state, SubsystemCollection& scope, uint32 recordIndex )
        : _state{ state }
        , _scope{ scope }
        , _recordIndex{ recordIndex }
    {
    }

    expected<void> ScopedEngineSubsystemFactory::resolveDependencyOf( uint64 typeHash, uint64 lookupHash ) const
    {
        return _state.resolve( _recordIndex, typeHash, lookupHash );
    }

    void ScopedEngineSubsystemFactory::requireDependency( uint64 typeHash, uint64 lookupHash, const utf8* pLookup ) const
    {
        const expected<void> resolved = resolveDependencyOf( typeHash, lookupHash );
        if ( resolved.has_value() == false )
            FatalFormat::reportFatalError( "엔진 서브시스템 공장의 받기(%#): %#", pLookup, resolved.error() );
    }

    EngineSubsystemLinkResult EngineRegistrationList::SlotTable::linkSubsystemSlots( const ISubsystemLocator& subsystems )
    {
        // 칸은 타입마다 프로세스에 하나다 — 두 번째 범위가 덮으면 앞 엔진의 조회가 소리 없이 다른 객체로 간다. 덮지 않고 알린다.
        if ( _pLinkedScope != nullptr )
            return EngineSubsystemLinkResult{ EngineSubsystemLinkType::AlreadyLinked, nullptr };
        for ( const EngineSubsystemSlotRegistration* pRecord = _chain.getHead(); pRecord != nullptr; pRecord = pRecord->_pNext )
        {
            pRecord->_pSlot->_pBound = EngineSubsystemRegistrationInternal::findInScopeChain( &subsystems, pRecord->_typeHash );
            pRecord->_pSlot->_pOwner = EngineSubsystemRegistrationInternal::findOwner( &subsystems, pRecord->_typeHash );
        }
        _pLinkedScope              = &subsystems;
        const utf8* const pMissing = findMissingRequiredSubsystem();
        if ( pMissing != nullptr )
            return EngineSubsystemLinkResult{ EngineSubsystemLinkType::MissingRequired, pMissing };
        return EngineSubsystemLinkResult{ EngineSubsystemLinkType::Linked, nullptr };
    }

    void EngineRegistrationList::SlotTable::unlinkSubsystemSlots( const ISubsystemLocator& subsystems )
    {
        if ( _pLinkedScope != &subsystems )
            return; // 묶지 못한 범위(두 번째 엔진)는 앞 엔진의 칸을 비우지 않는다
        for ( const EngineSubsystemSlotRegistration* pRecord = _chain.getHead(); pRecord != nullptr; pRecord = pRecord->_pNext )
        {
            pRecord->_pSlot->_pBound = nullptr;
            pRecord->_pSlot->_pOwner = nullptr;
        }
        _pLinkedScope = nullptr;
    }

    bool EngineRegistrationList::SlotTable::isHostOnlySubsystem( uint64 typeHash ) const
    {
        for ( const EngineSubsystemSlotRegistration* pRecord = _chain.getHead(); pRecord != nullptr; pRecord = pRecord->_pNext )
        {
            if ( pRecord->_typeHash == typeHash )
                return pRecord->_visibility != SubsystemVisibility::GameVisible;
        }
        return false;
    }

    const utf8* EngineRegistrationList::SlotTable::findMissingRequiredSubsystem() const
    {
        const utf8* pMissing = nullptr;
        for ( const EngineSubsystemSlotRegistration* pRecord = _chain.getHead(); pRecord != nullptr; pRecord = pRecord->_pNext )
        {
            const bool bMissing      = pRecord->_requirement == Requirement::Required && pRecord->_pSlot->_pBound == nullptr;
            const bool bFirstMissing = bMissing && ( pMissing == nullptr || EngineSubsystemRegistrationInternal::isNameBefore( pRecord->_pTypeName, pMissing ) );
            if ( bFirstMissing )
                pMissing = pRecord->_pTypeName;
        }
        return pMissing;
    }

    void EngineRegistrationList::SlotTable::linkModuleSubsystems( SubsystemCollection& outScope, bool bGameModuleOnly, bool bSkipAlreadyBound ) const
    {
        const SubsystemVisibility required = bGameModuleOnly ? SubsystemVisibility::GameVisible : SubsystemVisibility::HostOnly;
        for ( const EngineSubsystemSlotRegistration* pRecord = _chain.getHead(); pRecord != nullptr; pRecord = pRecord->_pNext )
        {
            void* const pService  = pRecord->_pSlot->_pBound;
            const bool  bVisible  = pRecord->_visibility >= required;
            const bool  bFresh    = bSkipAlreadyBound == false || outScope.findInScope( pRecord->_typeHash ) == nullptr;
            const bool  bBindable = pService != nullptr && bVisible;
            if ( bBindable && bFresh )
            {
                SW_LOW_LEVEL_ASSERT( pRecord->_pfnRegisterBorrowed( outScope, pService ), "Engine service %s is bound twice - each registration is a distinct type and the caller passes a fresh scope",
                                     pRecord->_pTypeName );
            }
        }
    }

    const EngineSubsystemRegistration* EngineRegistrationList::FactoryTable::findSubsystemRegistration( uint64 typeHash ) const
    {
        for ( const EngineSubsystemRegistration* pRecord = _chain.getHead(); pRecord != nullptr; pRecord = pRecord->_pNext )
        {
            if ( pRecord->_typeHash == typeHash )
                return pRecord;
        }
        return nullptr;
    }

    expected<void> EngineRegistrationList::FactoryTable::collectStageSubsystems( EngineSubsystemPhase stage, vector<const EngineSubsystemRegistration*>& outListRecord ) const
    {
        outListRecord.clear();
        for ( const EngineSubsystemRegistration* pRecord = _chain.getHead(); pRecord != nullptr; pRecord = pRecord->_pNext )
        {
            if ( findSubsystemRegistration( pRecord->_typeHash ) != pRecord )
                return unexpected( Error{ Error::Type::AlreadyExists, "엔진 서브시스템을 두 줄이 등록했다", pRecord->_pTypeName } );
            if ( pRecord->_stage == stage )
                outListRecord.push_back( pRecord );
        }
        VectorUtil::sort( outListRecord, []( const EngineSubsystemRegistration* pLeft, const EngineSubsystemRegistration* pRight )
        { return EngineSubsystemRegistrationInternal::isNameBefore( pLeft->_pTypeName, pRight->_pTypeName ); } );
        return {};
    }

    void EngineRegistrationList::FactoryTable::createSubsystems( EngineSubsystemPhase stage, SubsystemCollection& scope, EngineSubsystemFactoryContext& build ) const
    {
        vector<const EngineSubsystemRegistration*> listRecord;
        const expected<void>                       collected = collectStageSubsystems( stage, listRecord );
        if ( collected.has_value() == false )
            FatalFormat::reportFatalError( "엔진 서브시스템 등록: %#", collected.error() );
        if ( build._host == SubsystemHostMask::None )
            FatalFormat::reportFatalError( "엔진 서브시스템 등록: 호스트가 비어 있다(EngineSubsystemFactoryContext::_host)" );
        // 이 호스트에서 서지 않는 형식은 공장을 부르지 않는다(공장이 역할을 보고 거르지 않는다). 받는 쪽은 `resolve` 가 막는다.
        VectorUtil::removeIf( listRecord, [&build]( const EngineSubsystemRegistration* pRecord )
        { return Subsystem::overlapsHostMask( pRecord->_host, build._host ) == false; } );
        EngineSubsystemPhaseState state{ *this, stage, std::move( listRecord ), scope, build };
        state.runAll();
    }
} // namespace sw::engine
