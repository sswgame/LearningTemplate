/**
 * @file AsyncLoadState.h
 * @brief 비동기로 받아 오는 것(에셋 · 팩 청크 · 머티리얼 · 텍스처 올리기 · RHI 전송 · 스트리밍 읽기 · 내비 타일 · 메시 · 이름 해석 · 온라인 목록) 하나의 단계와,
 *        비동기 일을 기다리는 방식(`AsyncWait`) · 돌릴 스레드(`TaskExecutionThread`) · 차례(`Priority`)입니다.
 * @details 층마다 따로 두던 로드 · 읽기 · 올리기 상태(Loading · Reading · Pending / Ready · Loaded · Read · Complete · Resolved / Failed)를 이 하나로 쓴다.
 *          아직 요청하지 않은 상태가 없는 자리는 `Pending` 에서 시작한다. Core 에는 리플렉션(`ENUM()`)이 없어 평범한 enum 이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /** @brief 결과를 나중에 받는 요청 하나(에셋 로드 · 머티리얼 PSO · 길찾기 · 썸네일 · 에디터 잡 · 필수 표 · 서비스 연결)의 단계입니다. */
    enum class AsyncLoadState : uint8
    {
        Idle = 0, ///< 아직 요청하지 않았다(내리거나 묻기 전)
        Pending,  ///< 요청했고 끝나지 않았다
        Ready,    ///< 받았다. 쓸 수 있다
        Failed,   ///< 받지 못했다(까닭은 받는 쪽이 남겼다)
    };

    /**
     * @brief 비동기 일이 끝날 때까지 이 스레드가 막고 기다릴지입니다(에셋 완료 단계 · 텍스처 올리기 · 업로드 펌프).
     * @details 언리얼 `FlushAsyncLoading` 이 `Block`, 프레임마다 한 걸음 미는 펌프가 `Poll` 자리다.
     */
    enum class AsyncWait : uint8
    {
        Poll = 0, ///< 기다리지 않는다. 끝나지 않았으면 그 상태(`Pending` · `Busy`)를 그대로 돌려준다
        Block,    ///< 끝날 때까지 이 스레드가 기다린다(동기 API 의 `wait()`)
    };

    /**
     * @brief 일을 어느 스레드에서 돌릴지입니다(에셋 로드 시작 · 머티리얼 PSO 생성 · 에디터 잡).
     * @details 언리얼 `LoadPackageAsync`(워커)와 동기 `LoadObject`(부른 스레드), `ENamedThreads::AnyThread` 와 지금 스레드의 자리다.
     *          `Worker` 를 받아도 워커를 쓸 수 없는 곳(엔진 태스크가 없는 도구 · 쿠킹 중)은 부른 스레드에서 돌린다. 그 판단은 받는 쪽이 한다.
     */
    enum class TaskExecutionThread : uint8
    {
        Worker = 0,    ///< 워커(태스크 풀이나 그 일의 전용 스레드)에 맡긴다
        CallingThread, ///< 부른 스레드에서 그 자리에서 돌린다
    };

    /**
     * @brief 일의 차례를 정하는 우선순위입니다. 값이 클수록 먼저 처리한다. IO 큐(`AsyncFileIOSubsystem`) · 태스크 큐(`TaskSubsystem`) · 스트리밍 소스(셀 · 텍스처 밉)가 같은 값을 쓴다.
     * @details 큐마다 줄 수는 다르고, 줄 수가 적은 큐는 받는 경계에서 값을 접는다(태스크는 세 줄, `TaskHandle::setPriority`).
     *          언리얼은 `EAsyncIOPriorityAndFlags` · `ETaskPriority` · `EStreamingSourcePriority` 로 나눴지만 셋 다 차례 비교만 하므로 한 열거로 둔다.
     */
    enum class Priority : uint8
    {
        Lowest,  ///< 미리 읽기 · 멀리 있는 스트리밍 소스
        Low,     ///< 백그라운드 I/O · 에셋 파싱 · 통계
        Normal,  ///< 보통 에셋 로드 · 일반 게임플레이 계산(기본값)
        High,    ///< 화면에 곧 보일 것 · 프레임에 걸린 렌더링 · 물리
        Highest, ///< 프레임이 기다리는 것 · 가장 급한 스트리밍 소스
    };

    /** @brief `Priority` 의 단계 수 · 이름입니다. Core 열거라 리플렉션(`EnumNameCache::getEnumName`)이 닿지 않아 이름을 여기서 낸다. */
    struct PriorityInfo
    {
        static constexpr uint32 kCount = 5; ///< 단계 수(IO 큐 줄 수)

        /** @brief 열거자 이름입니다. 범위 밖이면 "Unknown" 입니다. */
        static constexpr const utf8* getName( Priority priority )
        {
            constexpr const utf8* kArrName[kCount] = { "Lowest", "Low", "Normal", "High", "Highest" };
            const uint32          index            = static_cast<uint32>( priority );
            return index < kCount ? kArrName[index] : "Unknown";
        }
    };
} // namespace sw
