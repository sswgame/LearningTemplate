/**
 * @file EngineThreadAccess.h
 * @brief 엔진 코드가 스레드 · 작업 풀에 닿는 길입니다. 스레드 주인이 스레드 열쇠(`ThreadCreationKey`)를 받는 곳이자 포크-조인 병렬 도우미(`EngineThreadAccess::parallelFor`)의 자리다.
 * @details Core 의 열쇠는 이 형식을 모르고 `PassKeyAccess<ThreadCreationKey>` 만 친구로 받는다. 엔진의 어느 클래스가 스레드를 만드는지는 아래 친구 목록이 정한다.
 *          엔진 주인을 더하거나 뺄 때 Core 헤더를 고치지 않는다(`EditorThreadAccess` 와 같은 꼴).
 *          그 밖의 병렬 일은 스레드를 만들지 않고 작업 풀에 맡긴다. 서비스가 연결돼 있으면 잡으로, 아니면 현재 스레드에서 돌린다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/thread.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    class Win32SplashBackend;
    class LinuxSplashThread;
    class AlsaAudioBackend;
    class AudioRenderThread;
    class WebAudioBackend;
    struct PhysicsBackend;
    class RenderThread;
    class MaterialPSOBuilder;
    class ShaderCacheSubsystem;
    class TelemetrySpool;
    class HostNameResolver;
    class UserSettingsSubsystem;

    /** @struct EngineThreadAccess @brief 엔진 작업 풀에 병렬 일을 내고, 아래 엔진 주인에게만 스레드 열쇠를 냅니다. */
    struct EngineThreadAccess : private PassKeyAccess<ThreadCreationKey>
    {
        /**
         * @brief 엔진 코드의 병렬 for 입구입니다. 엔진의 작업 풀을 넣어 `TaskSubsystem::parallelFor` 를 부릅니다(본문 모양 · 나누는 방식은 그쪽 그대로).
         * @details 병렬 시스템 하나의 모양은 "상태를 가진 시스템 타입 + 이 호출 + 매니저 단계 한 줄" 입니다(트랜스폼 플러시 · 씬 수집 · 제자리 갱신).
         *          태스크 그룹을 만들고 기다리는 코드를 시스템마다 다시 쓰지 마십시오. 서비스가 아직 연결되지 않은 곳(테스트 초기 · 도구)에서는 풀 없이 불러
         *          현재 스레드가 한 번에 돈다. 항목 비용을 모르면 `ParallelSchedule::byCost()`, 알면 `serialBelow( n )` 입니다. 디스패치 최소 비용(잠든 풀 ~34 us,
         *          워커가 깨어 있으면 ~7 us)보다 작은 일은 나누면 오히려 느려집니다. 워커는 컨테이너를 만지지 말고 포인터 · 출력 칸만 받으십시오.
         */
        template <typename... Args>
        static void parallelFor( Args&&... args )
        {
            TaskSubsystem::parallelFor( findTaskPool(), std::forward<Args>( args )... );
        }

        /** @brief 엔진의 작업 풀입니다. 서비스가 연결되지 않았으면 nullptr 입니다. `TaskSubsystem::parallelReduce` · `parallelCollect` · `parallelSort` 에 넘깁니다(널이면 현재 스레드가 돈다). */
        static TaskSubsystem* findTaskPool() { return engine::EngineScopeUtil::isEveryEngineSubsystemBound() ? &engine::EngineScopeUtil::getSubsystem<TaskSubsystem>() : nullptr; }

        /**
         * @brief 병렬 본문이 스레드마다 하나씩 쓰는 스크래치 슬롯의 수입니다. 워커마다 하나, 기다리면서 돕는 워커 아닌 스레드
         *        몫 몇 개입니다.
         * @details 잡마다 스크래치를 만들면 프레임당 청크 수만큼 할당합니다. 슬롯 배열을 이 크기로 한 번 잡아 두고, 본문이
         *          `getParallelScratchSlot()` 으로 자기 칸을 찾습니다. 돕는 스레드가 메인 하나만이 아니라는 것(렌더 · 로더도
         *          기다리며 돕습니다)은 `TaskSubsystem::getScratchSlotCount` 주석에 있습니다.
         */
        static uint32 getParallelScratchSlotCount()
        {
            return engine::EngineScopeUtil::isEveryEngineSubsystemBound() ? engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().getScratchSlotCount() : 1;
        }

        /**
         * @brief 지금 스레드가 작업 풀의 워커이면 true 입니다(서비스가 없으면 false).
         * @details "메인 스레드 전용" 정적 칸(창 · 입력 · 에디터 UI 초기화)이 `SW_ASSERT( EngineThreadAccess::isOnPoolWorker() == false )` 로 근거를 코드에 둔다.
         *          창 메시지는 OS 가 창을 만든 스레드에서만 주고, 엔진이 다른 스레드를 만드는 길은 작업 풀과 아래 친구 목록뿐이라 이 한 검사가 "동시 첫 호출 없음" 을 지킨다.
         */
        static bool isOnPoolWorker()
        {
            return engine::EngineScopeUtil::isEveryEngineSubsystemBound() && TaskSubsystem::isOnPoolWorkerThread();
        }

        /** @brief 지금 스레드의 스크래치 슬롯입니다. 워커면 그 번호, 아니면 그 스레드가 처음 물을 때 받은 고유한 도우미 칸입니다. */
        static uint32 getParallelScratchSlot()
        {
            if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
                return 0;
            return engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().getOrCreateCurrentThreadScratchSlot();
        }

    private:
        friend class Win32SplashBackend;    // 스플래시 창의 메시지 루프(GetMessageW 가 막는다). 기동 스레드가 몇 초씩 막혀도 창이 답한다(언리얼 FWindowsSplash)
        friend class LinuxSplashThread;     // X11 · Wayland 스플래시의 이벤트 루프(poll 이 막는다). 컴포지터 핑에 늘 답한다(언리얼 FLinuxSplash)
        friend class AlsaAudioBackend;      // ALSA 쓰기가 장치 버퍼가 빌 때까지 막는다
        friend class AudioRenderThread;     // 오디오 믹스. 장치 콜백(XAudio2 · AAudio)이 링에서 꺼내기만 하게 앞서 렌더하고, 링이 찰 때까지 막는다
        friend class WebAudioBackend;       // 믹서 스레드(웹 오디오 워클릿에 고정 간격으로 넣는다)
        friend struct PhysicsBackend;       // 씬마다 띄우는 솔버 워커(2D 솔버가 공유 풀에서 교착한다). 씬 · 워커에 열쇠를 넘긴다
        friend class RenderThread;          // 게임 스레드와 한 프레임 겹쳐 도는 고정 스레드(언리얼 RenderThread)
        friend class MaterialPSOBuilder;    // PSO 생성. 드라이버가 직렬이라 하나가 워커를 수 ms 막는다(DedicatedWorker)
        friend class ShaderCacheSubsystem;  // 디스크를 읽지 않는 스레드(렌더 스레드)가 기다리는 셰이더 로드 · 컴파일(DedicatedWorker)
        friend class TelemetrySpool;        // 텔레메트리 스풀 쓰기 · 올리기(DedicatedWorker)
        friend class HostNameResolver;      // 이름 해석(getaddrinfo)(DedicatedWorker). HTTP 클라이언트 · 키트 HTTP/2 클라이언트가 멤버로 둔다
        friend class UserSettingsSubsystem; // 설정 파일의 내구 쓰기(FileWriter, DedicatedWorker). fsync 가 게임 스레드를 막지 않는다

        static ThreadCreationKey getKey() { return makeKey(); }
    };
} // namespace sw
