#include "pch.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Core/Base/atomic.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"

// 서브시스템 타입의 정의는 하나도 필요 없다. 칸은 타입마다 그 객체를 범위에 넣는 .cpp 의 등록 줄이 정의하고 엔진의 등록 목록에 단다 —
// 이 파일은 목록을 걸으며 타입 해시로 찾아 칸에 둘 뿐이다(매니저 헤더를 끌어오면 이 접착 파일이 엔진 전체에 의존하게 된다).

namespace sw
{
    namespace
    {
        /**
         * @brief 엔진이 든 등록 목록 가운데 칸을 모두 묶은 것입니다(엔진이 소유한다). 묶기 전 · 끊은 뒤에는 nullptr 이고, 그 자체가 `isEveryEngineSubsystemBound()` 의 답이다.
         * @details `Component::getTypeInfo()` 가 캐스트마다 이것을 부르므로 부를 때마다 필수 칸을 훑으면 캐스트 비용의 절반이 됩니다.
         */
        atomic<const engine::EngineRegistrationList*> s_pLinkedRegistrationList{ nullptr };
    } // namespace

    namespace engine
    {
        EngineSubsystemLinkResult EngineScopeUtil::linkEngineSubsystems( EngineRegistrationList& list, const ISubsystemLocator& subsystems )
        {
            if ( s_pLinkedRegistrationList.load( std::memory_order_acquire ) != nullptr )
                return EngineSubsystemLinkResult{ EngineSubsystemLinkType::AlreadyLinked, nullptr }; // 칸은 프로세스에 하나라 앞 엔진의 목록을 그대로 둔다
            const EngineSubsystemLinkResult result = list._slots.linkSubsystemSlots( subsystems );
            if ( result.isLinked() )
                s_pLinkedRegistrationList.store( &list, std::memory_order_release );
            return result; // 필수 칸이 비면 찾은 칸은 남는다 — 서지 못한 호스트도 종료하며 그 칸을 읽고, 끊기가 비운다
        }

        void EngineScopeUtil::unlinkEngineSubsystems( EngineRegistrationList& list, const ISubsystemLocator& subsystems )
        {
            if ( list._slots.findLinkedScope() != &subsystems )
                return; // 묶지 못한 엔진의 종료가 앞 엔진의 칸을 비우지 않는다
            list._slots.unlinkSubsystemSlots( subsystems );
            s_pLinkedRegistrationList.store( nullptr, std::memory_order_release );
        }

        const ISubsystemLocator* EngineScopeUtil::getEngineSubsystems()
        {
            const EngineRegistrationList* const pList = s_pLinkedRegistrationList.load( std::memory_order_acquire );
            return pList != nullptr ? pList->_slots.findLinkedScope() : nullptr; // 칸을 묶은 범위가 곧 조회 창구다
        }

        bool EngineScopeUtil::isEveryEngineSubsystemBound()
        {
            return s_pLinkedRegistrationList.load( std::memory_order_acquire ) != nullptr;
        }

        bool EngineScopeUtil::isHostOnlySubsystem( uint64 typeHash )
        {
            const EngineRegistrationList* const pList = s_pLinkedRegistrationList.load( std::memory_order_acquire );
            return pList != nullptr && pList->_slots.isHostOnlySubsystem( typeHash );
        }

        void EngineScopeUtil::collectInitializedSubsystems( vector<Subsystem*>& outListSubsystem )
        {
            outListSubsystem.clear();
            vector<const ISubsystemLocator*> listScope;
            for ( const ISubsystemLocator* pScope = getEngineSubsystems(); pScope != nullptr; pScope = pScope->getParentScope() )
            {
                listScope.push_back( pScope );
            }
            for ( size_t index = listScope.size(); index > 0; --index )
            {
                listScope[index - 1]->collectInitializedSubsystems( outListSubsystem );
            }
        }

        void EngineScopeUtil::notifyGameInstanceBoundary( GameInstanceBoundary boundary )
        {
            vector<Subsystem*> listSubsystem;
            collectInitializedSubsystems( listSubsystem );
            // 초기화의 역순 — 화면을 든 서브시스템(알림 · 자막)이 화면 스택보다, 화면 스택이 입력보다 먼저 비운다(종료와 같은 순서).
            for ( size_t index = listSubsystem.size(); index > 0; --index )
            {
                listSubsystem[index - 1]->resetGameInstanceState( boundary );
            }
        }

        void EngineScopeUtil::linkModuleSubsystems( SubsystemCollection& outScope, bool bGameModuleOnly, bool bSkipAlreadyBound )
        {
            const EngineRegistrationList* const pList = s_pLinkedRegistrationList.load( std::memory_order_acquire );
            if ( pList != nullptr ) // 묶지 않았으면 채워진 칸이 없다
                pList->_slots.linkModuleSubsystems( outScope, bGameModuleOnly, bSkipAlreadyBound );
        }
    } // namespace engine
} // namespace sw
