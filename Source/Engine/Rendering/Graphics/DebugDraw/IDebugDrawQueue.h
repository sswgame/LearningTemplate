/**
 * @file IDebugDrawQueue.h
 * @brief 디버그 지오메트리 큐의 엔진 창구입니다 — 엔진 코드가 선 · 구 · 상자 · 화살표 · 글 · 화면 고정 메시지를 넣고, 엔진 루프가 프레임을 닫고 월드 원점 이동을 알립니다.
 * @details 큐 · 보이는 목록 · 카테고리 토글 · 그리기는 개발 도구(`Dev/Tools/DebugDraw/DebugDrawQueueSubsystem`)가 들고 이 칸에 건다. 배포 구성은 개발 도구를 짓지 않아 칸이 비고,
 *          부르는 쪽은 칸을 찾아(`findSubsystem`) 비었으면 넣지 않는다. 언리얼 `UE_ENABLE_DEBUG_DRAWING` 이 배포에서 `DrawDebug*` 를 지우는 자리를 매크로 대신 빈 칸으로 둔다.
 *          자리는 씬 자리(`float3` — 월드 원점 기준 로컬)다. 넣기는 어느 스레드에서 해도 된다(구현이 잠근다). 칸의 정의는 엔진에 있어 개발 도구 없이도 읽는 쪽이 링크된다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Time/TimeSeconds.h"

namespace sw
{
    class Duration;

    /**
     * @class IDebugDrawQueue
     * @brief 파일 머리말 참고. 지속 시간 0 은 한 프레임, 그보다 크면 그 시간(초) 동안 남는다. 카테고리를 비우면 `Default` 다.
     */
    class SW_API IDebugDrawQueue
    {
    public:
        virtual ~IDebugDrawQueue() = default;
        // 가상 함수라 기본 인자를 두지 않는다(부르는 쪽의 정적 형식이 값을 정한다) — 한 프레임은 `Duration::zero()`, 기본 카테고리는 `{}` 를 적는다.
        virtual void drawLine( const float3& from, const float3& to, const float4& color, Duration durationSeconds, const hashed_string& category )          = 0;
        virtual void drawSphere( const float3& center, float32 radius, const float4& color, Duration durationSeconds, const hashed_string& category )        = 0;
        virtual void drawBox( const float3& center, const float3& halfExtent, const float4& color, Duration durationSeconds, const hashed_string& category ) = 0;
        virtual void drawArrow( const float3& from, const float3& to, const float4& color, Duration durationSeconds, const hashed_string& category )         = 0;
        virtual void drawText( const float3& position, string_view text, const float4& color, Duration durationSeconds, const hashed_string& category )      = 0;
        /** @brief 게임 화면에 고정된 글 한 줄을 띄웁니다(언리얼 `AddOnScreenDebugMessage`). 같은 @p key 의 줄이 남아 있으면 그 줄을 바꾸고, 키가 비면 늘 새 줄이다. */
        virtual void showScreenMessage( const hashed_string& key, string_view text, const float4& color, Duration durationSeconds ) = 0;

        /** @brief 이번 프레임에 넣은 것과 남은 것을 보이는 목록으로 확정하고 시간을 흘립니다. 엔진 루프가 프레임 끝에 한 번 부릅니다(게임 스레드). 0 이면(일시정지) 아무것도 빼지 않는다. */
        virtual void endFrame( GameSeconds deltaTime ) = 0;
        /** @brief 남은 도형을 @p delta 만큼 옮깁니다(월드 원점이 옮겨졌을 때 — 게임 스레드). */
        virtual void applyWorldOffset( const float3& delta ) = 0;

    private:
        SW_SUBSYSTEM_SLOT_WITH( IDebugDrawQueue, IDebugDrawQueue, build::PresentInDev<SubsystemSlot>, Optional, GameVisible );
    };
} // namespace sw
