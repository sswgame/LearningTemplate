/**
 * @file CanvasPainter.h
 * @brief 캔버스 칠하기 도구를 정의합니다. UI 단위의 모양을 물리 픽셀 사각형(`CanvasQuad`)으로 바꿔 그리기 목록에 쌓습니다.
 * @details 언리얼 Slate 의 `FSlateDrawElement::MakeBox`, `MakeText` 와 `FSlateElementBatcher` 가 하는 일을 한 곳에서 처리한다(유니티 UIR 의
 *          `MeshGenerationContext`, Godot `CanvasItem::draw_*` 에 해당한다). 변환, 자르기는 스택으로 관리하고(불투명도는 `CanvasDrawList::appendDrawList` 가 곱한다), 사각 자르기는 일괄의 가위로,
 *          둥근 자르기만 셰이더의 부호 거리로 처리한다. 같은 텍스처(최대 4개)와 같은 가위가 이어지면 한 일괄이 된다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/Core/RHISurfaceExtent.h"
#include "Engine/Text/FontFaceMetrics.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CanvasDrawList;
    struct CanvasQuad;
    struct CanvasTextureRef;
    class FontSubsystem;
    class GlyphCache;
    class Texture2D;

    /** @brief 칠할 모양 하나의 겉모습입니다(스타일이 위젯마다 계산해 주는 값). 길이는 UI 단위입니다. */
    struct CanvasBrush
    {
        shared_ptr<const Texture2D> _image{};                          ///< 이미지 객체. `_imagePath` 와 둘 다 비면 단색 사각형이다.
        hashed_string               _imagePath{};                      ///< 이미지 경로(DDS). 객체가 없을 때 렌더 스레드가 `TextureCache` 로 찾는다.
        float4                      _color{ 1.0f, 1.0f, 1.0f, 1.0f };  ///< 곧은 RGBA. 이미지면 이미지에 곱한다.
        float4                      _borderColor{};                    ///< 테두리 색(단색 사각형만)
        float4                      _cornerRadius{};                   ///< 왼쪽 위, 오른쪽 위, 오른쪽 아래, 왼쪽 아래 순서
        float4                      _nineSliceMargin{};                ///< 이미지 크기의 비율(왼쪽, 위, 오른쪽, 아래, 0..1). 0이면 늘이기다(Slate `FSlateBrush::Margin`).
        float4                      _uvRect{ 0.0f, 0.0f, 1.0f, 1.0f }; ///< 이미지에서 쓸 구간(u0, v0, u1, v1)
        float2                      _imageSize{};                      ///< 9-슬라이스 여백의 기준 크기(Slate `ImageSize`). 0이면 텍스처 픽셀 크기이고, 경로 이미지면 칠할 크기다.
        float32                     _borderWidth{ 0.0f };              ///< 테두리 두께(단색 사각형만)

        /** @brief 이미지(객체 또는 경로)가 있으면 true 입니다. */
        bool hasImage() const { return _image != nullptr || _imagePath.empty() == false; }
    };

    /** @brief 2×3 아핀 변환입니다(UI 단위). 점 p 는 `_axisX * p.x + _axisY * p.y + _translation` 으로 변환됩니다. */
    struct SW_API CanvasTransform
    {
        float2 _axisX{ 1.0f, 0.0f };
        float2 _axisY{ 0.0f, 1.0f };
        float2 _translation{};

        /** @brief 점을 변환합니다. */
        float2 transformPoint( const float2& point ) const;
        /** @brief 이 변환 다음에 @p child 를 적용하는 변환(부모 ∘ 자식)을 만듭니다. */
        CanvasTransform makeConcatenated( const CanvasTransform& child ) const;

    private:
        /** @brief 방향(평행 이동 없이)을 변환합니다. */
        float2 transformVector( const float2& vector ) const;
    };

    /**
     * @class CanvasPainter
     * @brief 그리기 목록 하나에 칠합니다(게임 스레드의 위젯 그리기 단계). 목록을 소유하지 않습니다.
     */
    REFLECT( DevReflect )
    class SW_API CanvasPainter
    {
    private:
        /** @brief 자르기 스택의 항목 하나입니다(물리 픽셀). */
        struct ClipState
        {
            float4  _bounds{};              ///< x0, y0, x1, y1. 가위가 되는 축 정렬 사각형이다.
            float4  _roundedBounds{};       ///< 둥근 자르기의 사각형(x0, y0, x1, y1)
            float32 _roundedRadius{ 0.0f }; ///< 0이면 둥근 자르기가 없다.
        };

    public:
        /** @brief 글리프 하나를 칠할 값입니다. 길이는 UI 단위입니다. */
        struct GlyphStyle
        {
            float4  _color{ 1.0f, 1.0f, 1.0f, 1.0f }; ///< 곧은 RGBA
            float4  _outlineColor{};                  ///< 외곽선 색(`_outlineWidth` > 0 일 때)
            float32 _fontSize{ 16.0f };               ///< em 하나의 크기
            float32 _outlineWidth{ 0.0f };            ///< 외곽선 두께
            uint8   _bFauxBold{ SW_FALSE };           ///< 굵은 면이 없어 SDF 임계값을 밀어 굵게 만든다.
            uint8   _bFauxItalic{ SW_FALSE };         ///< 기운 면이 없어 기울여 그린다.
        };

        REFLECT_BODY( DevReflect );
        /** @brief 사각형에 닿는 지금 상태(스택 맨 위의 변환 · 자르기, 배율, 앵커)입니다. 다른 칠하기 도구가 `restoreState` 로 이어받으면 같은 사각형을 냅니다. */
        struct State
        {
            optional<CanvasTransform> _transform{};
            optional<ClipState>       _clip{};
            float32                   _uiScale{ 1.0f };
            uint32                    _anchor{ 0 };
        };

        // 위젯 배치 없이 글 한 줄을 칠합니다(기본 글꼴 가족과 문화권 대체 체인, 셰이핑 · 커닝 없음). 개발 그림(테스트 이미지, 디버그 드로우 겹치기)이 쓴다.
        /** @brief @p origin(기준선 위의 첫 글리프 원점, UI 단위)부터 왼쪽에서 오른쪽으로 칠합니다. 글꼴에 없는 글자는 건너뜁니다. */
        static void drawTextLine( CanvasPainter& painter, FontSubsystem& fontService, string_view text, const float2& origin, const GlyphStyle& style, uint64 frameIndex );

        /** @brief 가짜 굵게의 임계값 이동량입니다(글꼴 픽셀 크기의 비율이며 윤곽이 양쪽으로 이만큼 밀립니다). */
        static constexpr float32 kFauxBoldEmFraction = 0.025f;
        /** @brief 가짜 기울임의 기울기입니다(아래로 1 내려갈 때 왼쪽으로 가는 양이며 약 11도입니다. 언리얼 Slate 의 가짜 이탤릭과 같은 값입니다). */
        static constexpr float32 kFauxItalicShear = 0.2f;

        /**
         * @param outCanvas 칠할 목록입니다(대상 크기 `_targetSize` 를 먼저 채워 두면 가위를 그 안으로 자릅니다).
         * @param uiScale     UI 단위에서 물리 픽셀로의 배율입니다.
         */
        CanvasPainter( CanvasDrawList& outCanvas, float32 uiScale );

        CanvasPainter( const CanvasPainter& )            = delete;
        CanvasPainter& operator=( const CanvasPainter& ) = delete;

        /** @brief 지금 변환, 자르기 아래에서 사각형을 칠합니다. 이미지가 있으면 이미지(9-슬라이스는 `drawImage`)를, 없으면 단색, 둥근 모서리, 테두리를 칠합니다. */
        void fillRect( const float2& position, const float2& size, const CanvasBrush& brush );
        /**
         * @brief 글리프 하나를 칠합니다. 아틀라스 사각형을 캐시에서 찾고(없으면 래스터화) SDF 사각형 하나를 냅니다. 빈 글리프(공백)는 내지 않습니다.
         * @param origin 기준선 위의 글리프 원점입니다(UI 단위).
         * @return 사각형을 냈으면 true 입니다(빈 글리프, 캐시 실패, 전부 잘린 경우는 false). 래스터화 예산이 차서 미룬 글리프도 false 이며 `getDeferredGlyphCount` 가 오릅니다.
         */
        bool drawGlyph( const float2& origin, FontFaceID face, uint32 glyphIndex, const GlyphStyle& style, GlyphCache& glyphCache, uint64 frameIndex );
        /** @brief 둥근 상자의 흐린 그림자를 칠합니다(상자는 @p offset 만큼 밀린 위치입니다). */
        void drawShadow( const float2& position, const float2& size, const float4& cornerRadius, const float4& color, float32 blur, const float2& offset );

        /** @brief 지금 상태를 값으로 뜹니다. */
        State captureState() const;
        /** @brief 변환 · 자르기 스택, 배율, 앵커를 @p state 로 바꿉니다(칠하는 목록과 미룬 글리프 수는 그대로). */
        void restoreState( const State& state );
        /**
         * @brief 켜면 `drawGlyph` 가 글리프 캐시를 읽기만 합니다(`GlyphCache::findGlyph`). 여러 스레드가 함께 칠할 때 쓰며, 그릴 글리프는 칠하기 전에 만들어 둡니다.
         * @details 캐시에 없는 글리프는 미룬 것으로 세어 다음 프레임에 다시 칠한다.
         */
        void setGlyphLookupOnly( bool bLookupOnly ) { _bGlyphLookupOnly = bLookupOnly ? SW_TRUE : SW_FALSE; }
        /** @brief 다른 칠하기 도구가 미룬 글리프 수를 더합니다. */
        void addDeferredGlyphCount( uint32 count ) { _deferredGlyphCount += count; }

        /**
         * @brief 자르기를 쌓습니다. 지금 자르기와의 교집합입니다. 사각 부분은 일괄의 가위가, 둥근 모서리(@p cornerRadius > 0)는 셰이더가 처리합니다.
         * @details 회전된 자르기는 그 축 정렬 경계 상자로 자른다(Slate 의 스텐실 자르기는 없다). 둥근 자르기는 가장 안쪽 하나만 셰이더가 본다.
         */
        void pushClip( const float2& position, const float2& size, float32 cornerRadius );
        void popClip();
        /**
         * @brief 지금 변환 뒤에 @p transform 을 적용한 원점 사각형(크기 @p size, UI 단위)이 지금 자르기 밖에 통째로 있으면 true 입니다. 자르기가 없으면 항상 false 입니다.
         * @details 위젯 그리기가 스크롤 밖 위젯을 제외하는 데 쓴다(Slate 의 자식 컬링과 같다. 위젯 사각형 기준이며 그림자나 넘친 자손은 보지 않는다).
         *          변환 스택을 건드리지 않으므로 1만 개 목록에서 항목마다 불러도 싸다.
         */
        bool isOutsideClip( const CanvasTransform& transform, const float2& size ) const;
        /**
         * @brief 지금 자르기의 세로 범위(위와 아래, 화면 UI 단위)를 반환합니다. 자르기가 없거나 변환이 쌓여 있으면 false 입니다.
         * @details 자식이 세로로 차례대로 놓이는 패널(세로 상자, 가로 흐름)이 보이는 자식 범위를 이분 탐색으로 찾는 데 쓴다.
         */
        [[nodiscard]] bool tryGetClipVerticalRange( float32& outTop, float32& outBottom ) const;
        /** @brief 변환을 쌓습니다(지금 변환 뒤에 적용합니다). */
        void pushTransform( const CanvasTransform& transform );
        void popTransform();
        /**
         * @brief 이제부터 내는 사각형에 붙일 화면 앵커 번호입니다(`CanvasQuad::_anchor`). 없으면 constant::InvalidIndex::kUint32 입니다.
         * @details 앵커 아래 사각형의 위치는 앵커 점 기준이라 자르기(가위)와 함께 쓸 수 없다. 앵커를 거는 쪽(위젯 그리기)이 자르기 없이 칠한다.
         */
        void   setAnchor( uint32 anchor ) { _anchor = anchor; }
        uint32 getAnchor() const { return _anchor; }
        /** @brief 지금 자르기가 쌓여 있으면 true 입니다. */
        bool hasClip() const { return _listClip.empty() == false; }
        /**
         * @brief 지금까지 `drawGlyph` 가 래스터화 예산(`GlyphCache::getOrCreateGlyph` 의 `Deferred`) 때문에 못 그린 글리프의 수입니다.
         * @details 그리기 순회가 위젯마다 앞뒤 값을 견줘, 못 그린 글리프가 있는 위젯을 다음 프레임에 다시 칠한다(`UIPaintContext`). 캐시가 빈 글리프 상태로 굳지 않게 하는 길이다.
         */
        uint32 getDeferredGlyphCount() const { return _deferredGlyphCount; }
        /**
         * @brief 칠할 목록을 바꿉니다. 변환, 자르기 스택은 그대로입니다(위젯 그리기가 위젯마다 자기 이미지 캐시로 바꿉니다).
         * @details 가위를 대상 안으로 자르는 크기(`_targetSize`)는 새 목록의 것을 쓴다.
         */
        void setDrawList( CanvasDrawList& outCanvas ) { _pDrawList = &outCanvas; }

    private:
        /** @brief 사각형 하나에 지금 변환, 자르기를 적용해 목록에 넣고 일괄을 고릅니다. 전부 잘리면 넣지 않습니다. */
        void appendQuad( CanvasQuad& quad, const CanvasTextureRef* pTexture );
        /** @brief 지금 일괄에 그 텍스처와 가위로 이어 붙일 수 있으면 그 일괄을, 아니면 새 일괄을 엽니다. 사각형의 텍스처 번호를 반환합니다. 텍스처가 없으면 비어 있습니다. */
        optional<uint32> selectBatch( const CanvasTextureRef* pTexture );
        /** @brief 자르기 스택 맨 위의 가위 사각형입니다(픽셀 정수이며 대상 안으로 자릅니다). 스택이 비지 않았을 때만 부르고, 전부 잘렸으면 비어 있습니다. */
        optional<RHILogicalRect> computeScissor() const;
        /** @brief UI 단위 사각형을 지금 변환으로 옮겨 물리 픽셀 사각형(위치, 크기, 축)을 채웁니다. */
        void placeRect( const float2& position, const float2& size, CanvasQuad& outQuad ) const;
        /**
         * @brief 이미지를 칠합니다. 여백(`_nineSliceMargin`)이 있으면 조각 아홉 개(가운데 조각은 늘려 그립니다)로 그리고, 사각형이 여백 합보다 작으면 여백을 비율대로 줄입니다.
         * @details 줄이는 규칙은 `SlicedSpriteDef` 의 월드 9-슬라이스와 같다. 크기가 0이 된 조각은 내지 않는다.
         */
        FUNCTION( TestCallable )
        void drawImage( const float2& position, const float2& size, const CanvasBrush& brush );

    private:
        CanvasDrawList*         _pDrawList; ///< 칠하는 목록(소유하지 않는다).
        vector<CanvasTransform> _listTransform;
        vector<ClipState>       _listClip;
        float32                 _uiScale;
        uint32                  _anchor;             ///< 사각형에 붙일 화면 앵커 번호(없으면 constant::InvalidIndex::kUint32)
        uint32                  _deferredGlyphCount; ///< 래스터화 예산 때문에 미룬 글리프 수입니다(`drawGlyph` 가 올린다).
        uint8                   _bGlyphLookupOnly;   ///< `setGlyphLookupOnly`
    };
} // namespace sw
