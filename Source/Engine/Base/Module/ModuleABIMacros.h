/**
 * @file ModuleABIMacros.h
 * @brief 모듈 C-ABI 표(`GameAPI` · `EditorAPI`)를 X 매크로 목록 하나로 선언하는 장치와, 표가 넘기는 불투명 핸들입니다. 목록 한 줄이 구조체 멤버 하나가 된다.
 *
 * @details 표는 함수 포인터를 순서대로 늘어놓은 구조체라 호스트와 모듈이 다른 헤더로 빌드되면 호스트가 엉뚱한 함수를 부른다(가운데에 하나 끼우면 뒤가 한 칸씩 밀린다).
 *          그 대조는 표마다 매기지 않고 모듈을 올리는 모든 길이 하나로 한다 — 빌드가 모듈마다 박는 엔진 ABI 다이제스트(Core · Engine 헤더 내용 지문,
 *          `engine::EngineABIUtil::isModuleBuiltWithThisEngine`)가 이 헤더들을 덮는다. 예전에는 표 글 해시를 따로 내보내 대조했는데, 같은 헤더를 덮는 두 번째 스탬프였다(언리얼 `BuildId` 하나 ·
 *          Godot GDExtension 의 호환 대조 한 곳과 같은 자리).
 */
#pragma once
#include "Core/Base/TypeAliases.h"

/** @brief 표 항목 하나를 구조체 멤버(빈 함수 포인터)로 펼칩니다. */
// NOLINTNEXTLINE(bugprone-macro-parentheses): 인자가 선언자 이름과 인자 목록이라 괄호를 씌우면 선언이 깨진다
#define SW_MODULE_ABI_ENTRY_MEMBER( ReturnType, Name, Params ) ReturnType( *Name ) Params{ nullptr };

namespace sw
{
    // ------------------------------------------------------------------------------
    // 불투명 핸들 — C ABI 테이블이 넘기는 값
    //    실제 타입은 넘기는 쪽이 소유한다. 받는 쪽은 역참조하지 않고 되돌려줄 뿐이다.
    //    테이블마다 흩어 두면 "경계를 넘는 값이 무엇인가" 에 답하는 자리가 없어진다.
    // ------------------------------------------------------------------------------
    /** @brief 윈도우 인스턴스를 가리키는 불투명(opaque) 핸들입니다. 호스트가 소유합니다. */
    using WindowHandle = void*;
    /** @brief RHI 디바이스를 가리키는 불투명(opaque) 핸들입니다. 호스트가 소유합니다. */
    using RHIDeviceHandle = void*;
    /** @brief 호스트가 연 업로드 구간 토큰(`RHIUploadPhase`)을 가리키는 불투명 핸들입니다. 그 호출 동안만 유효합니다. */
    using RHIUploadPhaseHandle = const void*;
    /** @brief 에디터 인스턴스를 가리키는 불투명(opaque) 핸들입니다. EditorModule 이 소유합니다. */
    using EditorHandle = void*;
    /** @brief 게임 인스턴스를 가리키는 불투명(opaque) 핸들입니다. SWGame 이 소유합니다. */
    using GameHandle = void*;
} // namespace sw
