/**
 * @file ImGuiKeyForward.h
 * @brief ImGui 가 받은 키보드 입력을 엔진 키 · 글자 입력 사건으로 바꿉니다.
 * @details 게임 뷰 패널을 다른 OS 창(ImGui 보조 뷰포트)으로 떼면 그 창의 키 메시지는 ImGui 백엔드만 받고 게임 입력(`InputSubsystem`)에는 닿지 않습니다.
 *          그 키를 ImGui 가 이번 프레임에 알게 된 변화에서 읽어 게임 입력에 넣을 사건으로 만듭니다. 키 ↔ ImGui 키 짝은 여기 한 곳에 둡니다(입력 맵 패널의 키 바인딩 잡기도 이것을 씁니다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/RawInputEvent.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

// ImGui 가 정의한 비범위 열거의 전방 선언이다 — 원본(`imgui.h`)과 같은 꼴이어야 한다.
// NOLINTNEXTLINE(cppcoreguidelines-use-enum-class)
enum ImGuiKey : int;

namespace sw::editor
{
    /**
     * @struct ImGuiKeyForward
     * @brief 이번 ImGui 프레임의 키보드 변화를 엔진 입력 사건으로 읽습니다. ImGui 컨텍스트가 있고 프레임 안(`NewFrame` 뒤)이어야 합니다.
     */
    struct ImGuiKeyForward
    {
        /** @brief 엔진 키에 짝인 ImGui 키입니다. 짝이 없으면 `ImGuiKey_None` 입니다. OS 키를 ImGui 에 넣는 플랫폼 백엔드도 이 짝을 쓴다(키 번호 → `Key` 는 `InputKeyTable`). */
        [[nodiscard]] static ImGuiKey toImGuiKey( Key key );
        /** @brief 수정 키(좌우 Ctrl · Shift · Alt · Super)면 그 `ImGuiMod_*` 이고, 아니면 `ImGuiKey_None` 입니다. ImGui 의 `io.KeyCtrl` · 단축키는 좌우 키가 아니라 이 값을 읽으므로 백엔드가 함께 넣어야 합니다. */
        [[nodiscard]] static ImGuiKey toImGuiModifier( Key key );
        /** @brief 엔진 키가 지금 ImGui 에서 눌려 있으면 true 입니다. 짝이 없는 키(`Key::Unknown`)는 false 입니다. */
        [[nodiscard]] static bool isKeyDown( Key key );
        /** @brief `findPressedKey` 가 볼 키입니다. */
        ENUM()
        enum class KeyFilter : uint8
        {
            Any,
            NonModifier, ///< 수정 키(`toImGuiModifier` 가 짝을 주는 키)는 건너뛴다
        };
        /** @brief 이번 프레임에 새로 눌린 키(자동 반복 제외) 하나를 돌려줍니다. 없으면 `Key::Unknown` 입니다. */
        [[nodiscard]] static Key findPressedKey( KeyFilter filter = KeyFilter::Any );
        /** @brief 이번 프레임에 눌리거나(자동 반복 포함) 떼어진 키를 @p outListEvent 에 덧붙입니다. 반복 표시(`_bRepeat`)는 입력 관리자가 적용할 때 채운다. */
        static void appendKeyChanges( vector<RawInputEvent>& outListEvent );
        /** @brief 이번 프레임에 ImGui 가 받은 글자 입력(`io.InputQueueCharacters`)을 글자마다 `TextInput` 사건으로 @p outListEvent 에 덧붙입니다. */
        static void appendTextInput( vector<RawInputEvent>& outListEvent );
        /**
         * @brief 이번 프레임에 새로 눌린 수정 키가 아닌 키 하나와 지금 누른 수정 키 마스크(`ModifierKey`)를 돌려줍니다(단축키 재배치가 받는 조합). 없으면 false 입니다.
         * @details 수정 키만 누른 프레임은 조합이 아니다 — Ctrl 을 먼저 누르고 U 를 누르면 U 의 프레임에 `Ctrl+U` 가 된다.
         */
        [[nodiscard]] static bool tryGetPressedChord( Key& outKey, ModifierKey& outModifierMask );
    };
} // namespace sw::editor
