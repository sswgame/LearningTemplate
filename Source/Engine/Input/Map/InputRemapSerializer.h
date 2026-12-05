/**
 * @file InputRemapSerializer.h
 * @brief 플레이어의 키 리매핑 파일(`<UserBindings>`)을 쓰고 읽는 직렬화를 선언합니다.
 * @details 맵 정의(`<InputMap>`, `InputMap::loadFromAsset` · `saveToAsset`)는 디자인 타임 데이터이고, 이 파일은 플레이어가 디스크에 남기는 런타임 데이터라서 수명과 위치가 다르다.
 *          언리얼 `UEnhancedInputUserSettings` 가 매핑 컨텍스트와 따로 플레이어 키 프로필을 저장하는 것과 같은 나눔이다.
 *          수정 키 이름(`Ctrl+Shift`)은 두 형식과 디버그 · 에디터 재배치 파일이 함께 쓰는 글자라 여기 하나에 둔다.
 *          두 형식이 함께 쓰는 `<action>` 원소 하나의 읽기 · 쓰기(`InputMapXML`)도 여기 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Input/Map/ActionBinding.h"

namespace sw
{
    class ValidationContext;
    class InputMap;
    class XMLNode;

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
} // namespace sw

namespace sw
{
    /**
     * @struct InputRemapSerializer
     * @brief 맵의 현재 바인딩 전체를 사용자 바인딩 XML 로 쓰고, 그 파일을 읽어 맵에 묶습니다.
     */
    struct SW_API InputRemapSerializer
    {
        /** @brief 맵의 모든 액션 · 바인딩을 @p filePath 에 씁니다. 경로가 비었거나 쓰지 못하면 false 입니다. */
        [[nodiscard]] static bool save( const InputMap& map, const AbsolutePath& filePath );
        /**
         * @brief @p filePath 의 사용자 바인딩을 읽어 @p map 에 묶습니다.
         * @return 파일이 없거나 깨진 칸이 있거나, 가상 커서가 마우스로 바꾸는 스틱 · 패드 버튼을 다시 묶은 바인딩이 있으면 false 입니다.
         *         그 바인딩은 넣지 않는다(맵 읽기와 같은 거절).
         */
        [[nodiscard]] static bool load( InputMap& map, const AbsolutePath& filePath );

        /** @brief `modifier` 속성 글자(`Ctrl`, `Ctrl+Shift` …)를 수정 키 마스크로 읽습니다. 모르는 이름 · 빈 글 · 같은 이름 두 번이면 false 입니다. */
        [[nodiscard]] static bool tryParseModifierNames( string_view text, uint8& outModifierMask );
        /** @brief 수정 키 마스크를 `modifier` 속성 글자로 씁니다(`Ctrl+Shift`). 0 이면 빈 글입니다. */
        static string formatModifierNames( uint8 modifierMask );
    };
} // namespace sw
