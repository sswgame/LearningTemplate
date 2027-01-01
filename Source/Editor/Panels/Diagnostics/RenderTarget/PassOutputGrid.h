/**
 * @file PassOutputGrid.h
 * @brief 패스 출력 나눠 보기(패스 고르기 · 그림 격자)와 한 점의 값 툴팁을 그립니다. 렌더 타깃 창과 씬 뷰 · 게임 뷰가 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Panels/Diagnostics/RenderTarget/Model/PassOutputViewModel.h"

namespace sw::editor
{
    /** @class PassOutputGrid @brief 나눠 보기 한 벌입니다. 그림 하나를 가리키면 모든 그림의 같은 자리에 십자를 긋고 그 점의 값을 모두 보입니다. */
    class PassOutputGrid
    {
    public:
        PassOutputGrid() = default;

        /** @brief 패스 고르기 줄과 그림 격자를 남은 영역에 그립니다. 그림을 눌렀으면 그 렌더 타깃의 이름, 아니면 빈 값입니다. */
        [[nodiscard]] optional<string> draw();
        /** @brief 그림 등록을 놓습니다. */
        void shutdown() { _viewModel.release(); }
        /** @brief 마지막으로 그린 그림 수입니다. */
        uint32 getTileCount() const { return static_cast<uint32>( _viewState._listTile.size() ); }
        /** @brief 이름 붙은 값 한 줄을 성분 수만큼 적습니다. 값 툴팁(나눠 보기 · 뷰의 픽셀 값 · 렌더 타깃 창의 G버퍼 해석)이 함께 씁니다. */
        static void drawValue( const utf8* pName, const float4& value, uint32 componentCount );

    private:
        PassOutputViewModel     _viewModel;
        PassOutputViewState     _viewState;
        vector<PassOutputValue> _listValue;
        optional<float2>        _hoveredUV; ///< 지난 프레임에 가리킨 자리([0, 1]). 모든 그림이 같은 자리에 십자를 긋는다
    };

    /** @class PassOutputPixelProbe @brief 뷰 이미지 위의 커서 아래 픽셀에서 패스 출력 값을 읽어 툴팁으로 보입니다. */
    class PassOutputPixelProbe
    {
    public:
        PassOutputPixelProbe()
            : _bEnabled{ SW_FALSE }
        {
        }

        /** @brief 툴바에 켜기 단추를 그립니다. */
        void drawToggle( const utf8* pAutomationTag );
        /**
         * @brief 켜졌으면 이미지(@p imageMin, @p imageSize — 화면 픽셀) 위 커서의 값을 툴팁으로 보입니다. @p bHovered 는 이미지가 호버됐는지입니다.
         * @param bMainView 이 뷰가 주 시점이면 true 입니다. 사본은 주 시점만 뜨므로 아니면 그 까닭을 보인다.
         */
        void draw( const float2& imageMin, const float2& imageSize, bool bHovered, bool bMainView );

    private:
        PassOutputViewModel     _viewModel;
        vector<PassOutputValue> _listValue;
        uint8                   _bEnabled : 1;
    };
} // namespace sw::editor
