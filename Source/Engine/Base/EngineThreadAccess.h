/**
 * @file EngineThreadAccess.h
 * @brief 엔진 층의 스레드 주인이 스레드 열쇠(`ThreadCreationKey`)를 받는 곳입니다.
 * @details Core 의 열쇠는 이 형식을 모르고 `KeyIssuer<ThreadCreationKey>` 만 친구로 받는다. 엔진의 어느 클래스가 스레드를 만드는지는 아래 친구 목록이 정한다.
 *          엔진 주인을 더하거나 뺄 때 Core 헤더를 고치지 않는다(`EditorThreadAccess` 와 같은 꼴).
 */
#pragma once
#include "Core/Concurrency/thread.h"

namespace sw
{
    class Win32SplashWindow;
    class LinuxSplashThread;
    class AlsaAudioBackend;
    class AudioRenderThread;
    class WebAudioBackend;
    struct PhysicsBackend;
    class RenderThread;
    class MaterialPSOBuilder;
    class ShaderCacheSubsystem;
    class TelemetrySubsystem;

    /** @struct EngineThreadAccess @brief 아래 엔진 주인에게만 스레드 열쇠를 냅니다. */
    struct EngineThreadAccess : private KeyIssuer<ThreadCreationKey>
    {
    private:
        friend class Win32SplashWindow;    // 스플래시 창의 메시지 루프(GetMessageW 가 막는다). 기동 스레드가 몇 초씩 막혀도 창이 답한다(언리얼 FWindowsSplash)
        friend class LinuxSplashThread;    // X11 · Wayland 스플래시의 이벤트 루프(poll 이 막는다). 컴포지터 핑에 늘 답한다(언리얼 FLinuxSplash)
        friend class AlsaAudioBackend;     // ALSA 쓰기가 장치 버퍼가 빌 때까지 막는다
        friend class AudioRenderThread;    // 오디오 믹스. 장치 콜백(XAudio2 · AAudio)이 링에서 꺼내기만 하게 앞서 렌더하고, 링이 찰 때까지 막는다
        friend class WebAudioBackend;      // 믹서 스레드(웹 오디오 워클릿에 고정 간격으로 넣는다)
        friend struct PhysicsBackend;      // 씬마다 띄우는 솔버 워커(2D 솔버가 공유 풀에서 교착한다). 씬 · 워커에 열쇠를 넘긴다
        friend class RenderThread;         // 게임 스레드와 한 프레임 겹쳐 도는 고정 스레드(언리얼 RenderThread)
        friend class MaterialPSOBuilder;   // PSO 생성. 드라이버가 직렬이라 하나가 워커를 수 ms 막는다(DedicatedWorker)
        friend class ShaderCacheSubsystem; // 디스크를 읽지 않는 스레드(렌더 스레드)가 기다리는 셰이더 로드 · 컴파일(DedicatedWorker)
        friend class TelemetrySubsystem;   // 텔레메트리 스풀 쓰기 · 올리기(DedicatedWorker)

        static ThreadCreationKey getKey() { return issueKey(); }
    };
} // namespace sw
