/**
 * @file UIBindingDef.h
 * @brief UI 문서의 바인딩 식 하나를 정의합니다. 문서 속성 값이 `{` 로 시작하면 위젯 필드에 넣지 않고 이 구조체로 분리합니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/UI/WidgetTree/WidgetGeometry.h"

namespace sw
{
    /**
     * @struct UIBindingDef
     * @brief 문서에서 분리한 바인딩 식 하나입니다(`_value="{bind:_health}"`). 식을 해석하는 일은 바인딩 단계(뷰모델, 설정, 현지화 텍스트)가 합니다.
     * @details 문서를 읽을 때 값으로 파싱하지 않고 분리해 두므로, 그 필드의 값 형식과 상관없이 식을 적을 수 있다(값 파싱 오류가 나지 않는다).
     *          문서 노드에서는 `_widget` 이 무효이고, 화면을 만들 때(`UIDocumentAsset::instantiate`) 그 위젯 번호가 채워진다.
     */
    struct UIBindingDef
    {
        string   _propertyPath{};             ///< 위젯 기준 프로퍼티 경로입니다(`_text` 또는 구조체 필드면 `_slot._offsetMin`).
        string   _expression{};               ///< 원문 그대로(`{bind:_health, mode=TwoWay}`)
        WidgetID _widget{ kInvalidWidgetID }; ///< 이 식이 붙은 위젯(인스턴스에서만)
        uint32   _sourceLine{ 0 };            ///< 문서의 줄(오류 문구)
    };
} // namespace sw
