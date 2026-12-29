/**
 * @file IVisualLogger.h
 * @brief 비주얼 로거의 쓰기 창구입니다 — 게임 코드가 판단의 근거를 글과 도형으로 적습니다(언리얼 `UE_VLOG` 자리).
 * @details 기록(고리 버퍼) · 질의 · 다시 보기 · 파일은 개발 도구(`Dev/Tools/DebugDraw/VisualLoggerSubsystem`)가 들고 이 칸에 건다. 배포 구성은 개발 도구를 짓지 않아 칸이 비고,
 *          부르는 쪽은 칸을 찾아(`findSubsystem`) 비었으면 적지 않는다(언리얼 `ENABLE_VISUAL_LOG` 가 배포에서 호출부째 지우는 자리를 매크로 대신 빈 칸으로 둔다). 문자열을 만들기 전에 `isEnabled` 로 먼저 묻는다.
 *          자리는 절대 자리(`AbsolutePosition`)다 — 적은 뒤 원점이 옮겨져도 같은 곳이다. 적기는 어느 스레드에서 해도 된다(병렬 틱).
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemSlot.h"

namespace sw
{
    struct AbsolutePosition;

    /**
     * @class IVisualLogger
     * @brief 파일 머리말 참고. 꺼져 있으면 적는 호출은 아무것도 하지 않는다.
     */
    class SW_API IVisualLogger
    {
    public:
        virtual ~IVisualLogger() = default;
        using DevService         = build::PresentInDev<IVisualLogger>; ///< 거는 쪽이 개발 도구뿐이라 배포는 조회도 없다

        /** @brief 기록이 켜져 있는가(`visuallog.on`). */
        [[nodiscard]] virtual bool isEnabled() const = 0;
        // 가상 함수라 기본 인자를 두지 않는다(부르는 쪽의 정적 형식이 값을 정한다) — 메모가 없으면 빈 글을 넘긴다.
        virtual void logText( uint64 objectID, const hashed_string& category, const AbsolutePosition& position, string_view text, const float4& color )                          = 0;
        virtual void logLine( uint64 objectID, const hashed_string& category, const AbsolutePosition& from, const AbsolutePosition& to, const float4& color, string_view note )  = 0;
        virtual void logSphere( uint64 objectID, const hashed_string& category, const AbsolutePosition& center, float32 radius, const float4& color, string_view note )          = 0;
        virtual void logBox( uint64 objectID, const hashed_string& category, const AbsolutePosition& center, const float3& halfExtent, const float4& color, string_view note )   = 0;
        virtual void logArrow( uint64 objectID, const hashed_string& category, const AbsolutePosition& from, const AbsolutePosition& to, const float4& color, string_view note ) = 0;
        /** @brief 프레임 번호를 하나 올립니다. 엔진 루프가 프레임 끝에 한 번 부릅니다. */
        virtual void endFrame() = 0;

    private:
        SW_SUBSYSTEM_SLOT( IVisualLogger, Optional, GameVisible );
    };
} // namespace sw
