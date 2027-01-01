#include "pch.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Core/Log/Logger.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"

// 서브시스템 타입의 정의는 하나도 필요 없다. 칸은 타입마다 그 객체를 범위에 넣는 .cpp 의 등록 줄이 정의하고 엔진의 등록 목록에 단다 —
// 이 파일은 목록을 걸으며 타입 해시로 찾아 칸에 둘 뿐이다(매니저 헤더를 끌어오면 이 접착 파일이 엔진 전체에 의존하게 된다).

namespace sw
{
    namespace engine
    {
        EngineRegistrationList& EngineScopeUtil::getRegistrationList()
        {
            static EngineRegistrationList s_registrationList{}; // 상수 초기화라 다른 TU 의 등록자가 먼저 와도 서 있고, 지킴 변수 없이 읽는다
            return s_registrationList;
        }

        const ISubsystemLocator* EngineScopeUtil::getEngineSubsystems()
        {
            return getRegistrationList().findLinkedScope();
        }

        bool EngineScopeUtil::isEveryEngineSubsystemBound()
        {
            return getEngineSubsystems() != nullptr;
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

        void EngineScopeUtil::notifyMemoryPressure( const MemoryPressureLevel level )
        {
            SW_LOG_INFO_ID( "Engine.MemoryPressure", "메모리 부족 통지(%#) - 캐시를 비운다", level == MemoryPressureLevel::Critical ? "Critical" : "Low" );
            vector<Subsystem*> listSubsystem;
            collectInitializedSubsystems( listSubsystem );
            // 초기화의 역순 — 에셋을 쥔 위층이 먼저 놓아야 에셋 캐시가 그 에셋을 거둔다.
            for ( size_t index = listSubsystem.size(); index > 0; --index )
            {
                listSubsystem[index - 1]->trimMemory( level );
            }
        }
    } // namespace engine
} // namespace sw
