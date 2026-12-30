// ProfilerBackendTest: 지점 이름 저장소와 태스크 프로파일 훅(외부 출력이 없으면 구간을 열지 않는다, nogpu).
#include "pch.h"

#include "Core/Task/TaskProfileListener.h"

#include "Engine/Diagnostics/Profiling/ProfileNameArena.h"
#include "Engine/Diagnostics/Profiling/ProfilerBackend.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestProfilerBackend )

using namespace sw;

/**
 * @brief [ProfilerBackendTest] 지점 문자열 셋(이름 · 함수 · 파일) 가운데 하나라도 자리가 없으면 아무것도 담지 않는다
 * @details 지점 등록(`registerZoneSite`)이 이 길을 쓴다. 이름만 담기고 함수 · 파일 칸이 nullptr 인 지점이 나오면 뷰어가 그것을 문자열로 읽는다.
 */
SW_TEST_CASE( ProfilerBackendTest, NameArenaInternsAllOrNothing )
{
    ProfileNameArena<16> arena;
    const utf8* const arrFit[] = { "Zone", "Fn", nullptr };
    const utf8*       arrOut[3]{};
    SW_REQUIRE_TRUE( arena.internAll( arrFit, arrOut ) );
    SW_EXPECT_TRUE( arrOut[0] != nullptr && arrOut[1] != nullptr && arrOut[2] != nullptr );
    SW_EXPECT_TRUE_MSG( arrOut[2] != nullptr && arrOut[2][0] == '\0', "nullptr text is stored as an empty string" );

    const utf8* const arrTooLong[] = { "Zone", "NewFunction", "File.cpp" };
    const utf8*       arrRejected[3]{};
    SW_EXPECT_FALSE( arena.internAll( arrTooLong, arrRejected ) );
    SW_EXPECT_TRUE( arena.intern( "Fn" ) == arrOut[1] );
    SW_EXPECT_NOT_NULL( arena.intern( "Remain" ) ); // 16 바이트에서 "Zone" · "Fn" · "" 가 쓴 9 를 뺀 7 바이트가 그대로 남았다
    SW_EXPECT_NULL( arena.intern( "x" ) );
}

#if SW_PROFILER_BACKEND_COMPILED
/**
 * @brief [ProfilerBackendTest] 태스크 훅은 함수 한 쌍을 다 갖고, 활성 출력이 없는 동안에는 구간을 열지 않는다(연 출력이 nullptr — 닫을 것이 없다)
 * @details `TaskProfileListener::bind` 에 꽂는 그 훅이다. 단위 테스트 프로세스는 외부 출력을 켜지 않는다.
 */
SW_TEST_CASE( ProfilerBackendTest, TaskListenerOpensNoZoneWithoutAnActiveBackend )
{
    const TaskProfileListener* pListener = test::ReflectedMethod<const TaskProfileListener*()>::callStatic<ProfilerBackend>( "getTaskProfileListener" );
    SW_REQUIRE_NOT_NULL( pListener );
    SW_REQUIRE_TRUE( pListener->_pBeginZone != nullptr && pListener->_pEndZone != nullptr );

    SW_REQUIRE_TRUE( ProfilerBackend::getActiveBackend() == nullptr );
    const TaskProfileListener::Zone zone = pListener->_pBeginZone( "ProfilerBackendTest.Task", TaskProfileListener::ZoneType::Execute );
    SW_EXPECT_TRUE( zone._pContext == nullptr );
}

#endif
SW_TEST_FILE_END()
