/**
 * @file InputRemapSerializer.h
 * @brief 플레이어의 키 리매핑 파일(`<UserBindings>`)을 쓰고 읽는 직렬화를 선언합니다.
 * @details 맵 정의(`<InputMap>`, `InputMap::loadFromAsset` · `saveToAsset`)는 디자인 타임 데이터이고, 이 파일은 플레이어가 디스크에 남기는 런타임 데이터라서 수명과 위치가 다르다.
 *          언리얼 `UEnhancedInputUserSettings` 가 매핑 컨텍스트와 따로 플레이어 키 프로필을 저장하는 것과 같은 나눔이다.
 *          수정 키 이름(`Ctrl+Shift`)은 맵 정의와 사용자 바인딩이 함께 쓰는 글자라 여기 하나에 둔다.
 *          두 형식이 함께 쓰는 `<action>` 원소 하나의 읽기 · 쓰기(`InputMapXML`)도 여기 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Platform/Input/Map/ActionBinding.h"

namespace sw
{
    class InputMap;
    struct InputMapActionParams;
    class ValidationContext;
    class XMLNode;

    /**
     * @struct InputMapBindingXML
     * @brief 바인딩 종류마다의 원소 읽기 · 쓰기입니다. 종류 표(`ActionBinding.cpp` 의 `BindingTypeInfo` 줄)가 종류에 잇고, `InputMapXML` 이 줄로 부릅니다.
     */
    struct InputMapBindingXML
    {
        static void readBind( const XMLNode& element, const InputMapBindingReadContext& context );
        static void readAxis1D( const XMLNode& element, const InputMapBindingReadContext& context );
        static void readChord( const XMLNode& element, const InputMapBindingReadContext& context );
        static void readVector2D( const XMLNode& element, const InputMapBindingReadContext& context );
        static void readStick( const XMLNode& element, const InputMapBindingReadContext& context );
        static void readMouseDelta( const XMLNode& element, const InputMapBindingReadContext& context );
        static void readMouseWheel( const XMLNode& element, const InputMapBindingReadContext& context );
        static void readVirtualJoystick( const XMLNode& element, const InputMapBindingReadContext& context );
        static void readAnyKey( const XMLNode& element, const InputMapBindingReadContext& context );
        static void readGyro( const XMLNode& element, const InputMapBindingReadContext& context );

        [[nodiscard]] static bool writeBind( const XMLNode& actionNode, const ActionBinding& binding );
        [[nodiscard]] static bool writeAxis1D( const XMLNode& actionNode, const ActionBinding& binding );
        [[nodiscard]] static bool writeChord( const XMLNode& actionNode, const ActionBinding& binding );
        [[nodiscard]] static bool writeVector2D( const XMLNode& actionNode, const ActionBinding& binding );
        [[nodiscard]] static bool writeStick( const XMLNode& actionNode, const ActionBinding& binding );
        [[nodiscard]] static bool writeMouseAxis( const XMLNode& actionNode, const ActionBinding& binding );
        [[nodiscard]] static bool writeVirtualJoystick( const XMLNode& actionNode, const ActionBinding& binding );
        [[nodiscard]] static bool writeAnyKey( const XMLNode& actionNode, const ActionBinding& binding );
        [[nodiscard]] static bool writeGyro( const XMLNode& actionNode, const ActionBinding& binding );
    };

    /**
     * @struct InputMapXML
     * @brief 입력 맵 정의(`<InputMap>`)와 사용자 바인딩(`<UserBindings>`)이 함께 쓰는 `<action>` 원소 하나를 맵에 읽고, 맵의 액션 하나를 원소로 씁니다.
     * @details 두 파일은 수명이 다르지만(디자인 데이터 · 플레이어 파일) 바인딩 원소는 같다. 원소마다의 칸은 `InputMapParams.h` 스키마이고 여기 하나가 읽고 쓴다.
     *          언리얼 Enhanced Input 이 매핑 컨텍스트와 플레이어 키 프로필에 같은 `FEnhancedActionKeyMapping` 을 쓰는 것과 같다.
     */
    struct InputMapXML
    {
        /**
         * @brief 원소 @p actionNode 의 액션과 바인딩을 @p map 에 더합니다. 바인딩이 `layer` 를 적지 않으면 액션의 것, 그것도 없으면 @p inheritedLayer 입니다.
         * @details 모르는 원소 · 속성, 빠진 필수, 모르는 키 이름은 오류이고 그 바인딩은 넣지 않는다(@p inoutbValid 를 내린다 — 조용히 버리지 않는다).
         */
        static void readAction( InputMap& map, const XMLNode& actionNode, const hashed_string& inheritedLayer, ValidationContext& context, bool& inoutbValid );
        /**
         * @brief `<action>` · `<override>` 원소의 머리 칸(이름 · 레이어 · 값 종류 · trigger)을 @p outParams 에 읽고 자식 원소 이름을 봅니다.
         * @details 묶음 읽기(`InputMap`)는 바인딩을 더하기 전에 이름으로 판정할 것(이미 있는 액션 · 덮을 대상)이 있어 머리와 바인딩 읽기를 가른다 — 원소에서 이름을 따로 엿보지 않는다.
         * @return 모르는 속성 · 원소 · 읽지 못한 칸이 있으면 @p inoutbValid 를 내리고 false 입니다.
         */
        [[nodiscard]] static bool tryReadActionParams( const XMLNode& actionNode, ValidationContext& context, InputMapActionParams& outParams, bool& inoutbValid );
        /** @brief 읽은 머리 칸 @p params 의 액션과 원소 @p actionNode 의 바인딩을 @p map 에 더합니다(`readAction` 의 뒤 절반, 레이어 · 오류 규칙이 같다). */
        static void readActionBindings( InputMap& map, const XMLNode& actionNode, const InputMapActionParams& params, const hashed_string& inheritedLayer, ValidationContext& context,
                                        bool& inoutbValid );
        /**
         * @brief 맵의 액션 @p action 을 @p parent 아래 `<action>` 하나로 씁니다. 바인딩마다 레이어와 트리거를 적어 액션 기본값에 기대지 않는다.
         * @return 형식이 담지 못하는 바인딩이 있으면 오류를 남기고 false 입니다(빼고 쓰면 다시 읽을 때 조용히 사라진다).
         */
        [[nodiscard]] static bool writeAction( const XMLNode& parent, const InputMap& map, const hashed_string& action );
        /**
         * @brief 액션 하나를 @p pElementName(`action` · `override`) 원소로 씁니다. 맵에 지금 없는 액션(뒤 파일이 덮거나 지운 정의)도 원래 파일에 남도록 값으로 받습니다.
         * @return 형식이 담지 못하는 바인딩이 있으면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool writeActionElement( const XMLNode& parent, const utf8* pElementName, const hashed_string& action, InputActionValueType valueType, const vector<ActionBinding>& listBinding );
    };

    /**
     * @struct InputRemapSerializer
     * @brief 플레이어가 기본에서 바꾼 액션만 사용자 바인딩 XML 로 쓰고, 그 파일을 읽어 맵의 현재 바인딩을 바꿉니다.
     * @details 디버그 키 · 에디터 단축키 · 게임 재배치가 모두 이 형식 하나를 쓴다. 덮는 단위는 액션이다(입력 맵 묶음의 `<override>` 와 같다).
     *          언리얼 `UEnhancedInputUserSettings` 는 키 매핑 하나씩, 유니티 Input System 은 바인딩 override 하나씩 저장하지만, 여기서는 바인딩을 번호로 짝짓고
     *          액션째 적어 바인딩 수가 바뀐 낡은 파일을 읽을 때 알아챈다.
     */
    struct SW_API InputRemapSerializer
    {
        /**
         * @brief 바인딩 하나라도 기본과 다른 액션(`InputMap::isActionRemapped`)을 @p filePath 에 씁니다. 바꾼 것이 없으면 파일을 지웁니다.
         * @return 경로가 비었거나, 형식이 담지 못하는 바인딩이 있거나, 쓰거나 지우지 못하면 false 입니다.
         */
        [[nodiscard]] static bool save( const InputMap& map, const AbsolutePath& filePath );
        /**
         * @brief @p filePath 의 사용자 바인딩으로 @p map 의 현재 바인딩을 액션마다 바꿉니다. 기본 바인딩은 그대로라 `InputMap::resetActionToDefault` 가 되돌립니다.
         * @details 맵에 없는 액션, 값 종류 · 바인딩 수 · 레이어가 맞지 않는 액션, 가상 커서와 겹치는 액션은 알리고 그 액션만 기본으로 둔다.
         * @return 경로가 비었거나 파일이 없으면 true 입니다(재배치하지 않은 플레이어). 파일을 읽지 못하거나 모르는 원소 · 깨진 칸이 있으면
         *         오류를 알리고 false 이며, 그때 @p map 은 바뀌지 않습니다.
         */
        [[nodiscard]] static bool load( InputMap& map, const AbsolutePath& filePath );

        /** @brief `modifier` 속성 글자(`Ctrl`, `Ctrl+Shift` …)를 수정 키 마스크로 읽습니다. 모르는 이름 · 빈 글 · 같은 이름 두 번이면 false 입니다. */
        [[nodiscard]] static bool tryParseModifierNames( string_view text, ModifierKey& outModifierMask );
        /** @brief 수정 키 마스크를 `modifier` 속성 글자로 씁니다(`Ctrl+Shift`). 0 이면 빈 글입니다. */
        static string formatModifierNames( ModifierKey modifierMask );
    };
} // namespace sw
