/**
 * @file LoopbackServerConfig.h
 * @brief 게임 포트를 루프백에 여는 서버 설정입니다. 설정 파일 없이 `NetSessionSubsystem::tryMakeServerParams` 를 부르는 테스트가 함께 씁니다.
 */
#pragma once
#include "Engine/System/Config/Network/ServerConfig.h"

namespace sw::test
{
    /** @brief 게임 포트를 루프백에 여는 서버 설정을 만듭니다. */
    struct LoopbackServerConfig
    {
        /** @brief 포트는 운영체제가 고르고(0), 필수 칸(연결 상한)을 채운 설정입니다. */
        static ServerConfig make()
        {
            ServerConfig config;
            config._listenAddress              = "127.0.0.1";
            config._gamePort                   = 0;
            config._maxGameConnectionsPerShard = 32;
            return config;
        }
    };
} // namespace sw::test
