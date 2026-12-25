/**
 * @file DevToolsVariables.h
 * @brief 정의한 파일 밖(에디터 · 다른 개발 도구)에서도 쓰는 개발 도구 전역 변수입니다. 뜻은 정의한 줄의 설명에 있습니다.
 * @details 읽는 쪽이 이름 글로 찾으면 정의의 이름이 바뀌어도 컴파일되고 실행에서만 빗나간다 — 그래서 심볼로 읽는다. 정의하는 .cpp 가 이 헤더를 include 해 형식이 어긋나면 컴파일이 멈춘다.
 *          참조는 일반 매크로다: 테스트용 참조 매크로는 경로 검사로 시작해 내보내기 표시를 앞에 붙일 수 없다. 개발 도구와 에디터는 Shipping 에 짓지 않으므로 두 매크로의 형식이 같다.
 *          클라이언트 전용 부분(`Client/`)의 변수는 그 기능의 헤더에 둔다(전용 서버가 짓지 않는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"

namespace sw
{
    // 상태 자리(`DevToolsHostSubsystem.cpp`)
    SW_DEV_TOOLS_API SW_EXTERN_GLOBAL_VARIABLE( GlobalDiskPath, gv_userSettingsFile );
    SW_DEV_TOOLS_API SW_EXTERN_GLOBAL_VARIABLE( GlobalDiskPath, gv_editorStateDir );
    SW_DEV_TOOLS_API SW_EXTERN_GLOBAL_VARIABLE( int32, gv_stateHashHistory );

    // 전용 서버의 개발 조종(`ServerDebugControl.cpp`)과 네트워크(`NetListenLaunchSubsystem.cpp`)
    SW_DEV_TOOLS_API SW_EXTERN_GLOBAL_VARIABLE_RANGE( int32, gv_debugChannelPort );
    SW_DEV_TOOLS_API SW_EXTERN_GLOBAL_VARIABLE( GlobalSecret, gv_debugChannelToken );
    SW_DEV_TOOLS_API SW_EXTERN_GLOBAL_VARIABLE( bool, gv_serverStartPaused );
    SW_DEV_TOOLS_API SW_EXTERN_GLOBAL_VARIABLE_RANGE( int32, gv_netListenPort );

    // 콘솔(`DevConsoleHost.cpp`)
    SW_DEV_TOOLS_API SW_EXTERN_GLOBAL_VARIABLE( GlobalString, gv_devConsoleExec );
    SW_DEV_TOOLS_API SW_EXTERN_GLOBAL_VARIABLE( int32, gv_standardInputCommands );

    // 측정(`FrameProfileSessionSubsystem.cpp` · `ProfilerLaunchSubsystem.cpp`)과 결정성 진단(`SceneWatches.cpp`)
    SW_DEV_TOOLS_API SW_EXTERN_GLOBAL_VARIABLE_RANGE( int32, gv_profileSeconds );
    SW_DEV_TOOLS_API SW_EXTERN_GLOBAL_VARIABLE( GlobalDiskPath, gv_profileReportPath );
    SW_DEV_TOOLS_API SW_EXTERN_GLOBAL_VARIABLE( GlobalDiskPath, gv_traceSaveOnExit );
    SW_DEV_TOOLS_API SW_EXTERN_GLOBAL_VARIABLE( int32, gv_automationHashDump );
} // namespace sw
