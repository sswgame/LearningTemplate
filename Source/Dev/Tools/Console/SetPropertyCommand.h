/**
 * @file SetPropertyCommand.h
 * @brief 활성 씬 오브젝트의 컴포넌트 프로퍼티 하나를 글로 바꾸는 개발 명령 `object.set <오브젝트> <컴포넌트> <프로퍼티> <값>` 입니다(언리얼 콘솔 `set` 자리).
 * @details 값 글은 `object.dump` 가 찍는 형식이고, 쓰기 · 알림은 인스펙터와 같은 길(`PropertySerializer::applyPropertyText` → `Component::onPropertyChanged`)이다.
 *          원격은 이 명령이 콘솔 줄이라 저절로 된다 — 서버의 디버그 채널이 같은 등록부를 부르고, 그 채널은 개발 빌드에만 있으며 루프백 · 토큰만 받는다(`ServerDebugControl::openChannel`).
 *          배포의 관리 채널은 등록부가 아니라 자기 허용 목록만 보아 이 명령에 닿지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

namespace sw
{
    class GameObject;
    struct DevCommandFailure;
    class DevCommandReply;

    /** @struct SetPropertyCommand @brief 파일 머리말 참고. */
    struct SW_DEV_TOOLS_API SetPropertyCommand
    {
        /**
         * @brief @p object 의 컴포넌트 @p componentName(형식 이름 또는 컴포넌트 이름)의 프로퍼티 @p propertyName 에 @p text 를 씁니다.
         * @return 다시 읽은 값의 글. 컴포넌트 · 프로퍼티가 없거나, 읽기 전용이거나, 글이 그 형식이 아니거나, 선언한 범위 밖이면 까닭을 담은 실패이고 값은 그대로다.
         */
        [[nodiscard]] static expected<DevCommandReply, DevCommandFailure> run( GameObject& object, string_view componentName, string_view propertyName, string_view text );
    };
} // namespace sw
