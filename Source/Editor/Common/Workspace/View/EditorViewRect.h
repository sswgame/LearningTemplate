/**
 * @file EditorViewRect.h
 * @brief 씬 뷰와 게임 뷰의 종류 · 화면 비율 · 이미지 사각형입니다. 렌더 타깃을 다시 맞출지와 게임 뷰 이미지 사각형을 어떻게 잡을지를 정합니다.
 * @details ImGui 없이 계산만 하므로 단위 테스트(`Test/Unit/`) 가 테스트한다. 패널은 그린 크기를 이 판정에 넘긴다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 에디터가 호스트에 그려 달라는 뷰의 종류입니다. */
    enum class EditorViewKind : uint8
    {
        Scene = 0, ///< 에디터 카메라, 격자, 기즈모, 피킹을 담는다(Scene 패널)
        Game,      ///< 활성 씬의 게임 카메라 출력과 화면 UI 를 담는다(Game 패널)
        Count
    };

    /** @brief 게임 뷰 이미지의 화면 비율입니다. 콤보 글은 `DisplayName` 이다. */
    ENUM()
    enum class EditorGameViewAspect : uint8
    {
        Free      ENUMERATOR( DisplayName = "Free Aspect" ) = 0, ///< 패널 전체를 쓴다
        Ratio16x9 ENUMERATOR( DisplayName = "16:9" ),            ///< 16:9 비율이며 남는 쪽은 레터박스로 둔다
        Count
    };
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 패널 안에서 이미지가 차지하는 사각형입니다. 패널 내용 영역의 왼쪽 위가 기준입니다. */
    struct EditorViewRect
    {
        float2 _offset{};
        float2 _size{};

        /**
         * @brief 현재 렌더 타깃 크기를 @p targetWidth x @p targetHeight 로 다시 만들어야 하는지 판정합니다.
         * @details 1픽셀 차이는 무시한다. 도크 분할의 반올림이 프레임마다 1픽셀씩 오가면 렌더 타깃을 매 프레임 다시 만들게 된다. 목표가 0 이면 만들지 않는다.
         */
        static bool needsResize( uint32 currentWidth, uint32 currentHeight, uint32 targetWidth, uint32 targetHeight );
        /**
         * @brief 게임 뷰 이미지 사각형을 정합니다. @p available 은 패널 내용 영역 크기입니다.
         * @details `Free` 는 영역 전체를 쓰고, `Ratio16x9` 는 영역 안에 16:9 로 가장 크게 넣어 가운데에 둔다. 크기는 렌더 타깃 크기와 같도록 정수 픽셀로 버림한다.
         */
        static EditorViewRect fit( const float2& available, EditorGameViewAspect aspect );
    };
} // namespace sw::editor
