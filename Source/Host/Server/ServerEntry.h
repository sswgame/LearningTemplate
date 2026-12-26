/**
 * @file ServerEntry.h
 * @brief 전용 서버 프로세스의 진입점 하나가 서버를 세우고 고정 틱 루프를 돌리고 내리는 입구(콘솔은 `main`, Windows 서비스는 서비스 디스패처가 부른다)와,
 *        서버 호스트가 읽는 커맨드라인 인자의 선언(`ServerArgumentList.xxx` 의 줄마다 상수 하나)입니다.
 * @details 서버 타깃만 이 인자를 안다 — 등록은 `ServerApp.cpp` 가 하고, 클라이언트 · 게임 타깃은 읽는 코드가 없어 철자를 거절한다.
 *          서비스 호스트(`WindowsServiceHost`)는 엔진이 서기 전에 `CommandLine::isFlagGivenBeforeParse` 로 같은 상수를 읽는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/CommandLine/CommandLine.h"

namespace sw
{
    /**
     * @struct ServerArguments
     * @brief 전용 서버가 읽는 인자의 철자 상수 모음입니다.
     */
    struct ServerArguments
    {
/** @brief ServerArgumentList.xxx 한 줄을 상수 하나로 펼칩니다. */
#define SW_REGISTER_ARGUMENT( name, valueSample, ... ) static constexpr CommandLineOption k##name{ __VA_ARGS__ };
#include "Host/Server/ServerArgumentList.xxx"

#undef SW_REGISTER_ARGUMENT
    };

    /** @brief 진입점이 부르는 서버 수명 한 벌입니다(본체 `ServerApp` 은 `ServerApp.cpp` 안에만 있다). */
    struct ServerEntry
    {
        /**
         * @brief 기동을 마치고 루프에 들어가기 직전에 불리는 함수입니다(서비스 호스트가 그때 RUNNING 을 알린다). 없으면 nullptr 을 넘긴다.
         * @param stopTimeoutMilliseconds 정지 요청 뒤 끝나기까지 걸릴 수 있는 시간(`ServerConfig::getStopTimeout`). 서비스 호스트의 정지 대기 힌트다.
         */
        using ReadyFunction = void ( * )( uint32 stopTimeoutMilliseconds );
        /** @brief 프로세스 본문입니다(콘솔 실행 · Windows 서비스 공용). 정상 종료면 0 이고, 엔진 · 게임이 끝내기를 청했으면 그 코드입니다(리플레이가 갈라짐 · 기록을 쓰지 못함 10, 기록을 못 읽음 11). */
        static int32 run( int32 argc, utf8* pArgv[], ReadyFunction pfnOnReady );
    };
} // namespace sw
