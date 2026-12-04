/**
 * @file EditorSceneIterationAccess.h
 * @brief 에디터가 씬 전체 순회 열쇠(`SceneIterationKey`)를 받는 공용 공급자입니다(계층 · 고르기 · 검사 · 저장 명령, 에디터 확장).
 * @details 에디터는 개발 도구 층 위에 서므로 그 층의 공급자(`DevSceneIterationAccess`)를 그대로 쓴다. 그래서 엔진의 열쇠 친구 목록에 에디터 이름이 없다.
 *          게임 · 키트 · 런타임 타깃은 Editor · DevTools 를 include 할 수 없어(`Config/Rules/Layers/TargetLayers.toml`) 컴포넌트 틱이 이 공급자에 닿지 못한다.
 */
#pragma once
#include "Dev/Tools/Diagnostics/DevSceneIterationAccess.h"

namespace sw::editor
{
    using EditorSceneIterationAccess = DevSceneIterationAccess;
} // namespace sw::editor
