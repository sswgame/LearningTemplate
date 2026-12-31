/**
 * @file CanvasDrawList.h
 * @brief 화면 2D 그리기 목록을 정의합니다. 사각형(셰이더 원소와 같은 배치), 일괄(텍스처 4개와 가위), 글리프 아틀라스 업로드로 이루어집니다.
 * @details 게임 스레드가 채우고 렌더 프레임 패킷에 실려 렌더 스레드가 읽는다(렌더 스레드는 위젯을 보지 못한다. 씬을 못 보는 것과 같은 규칙이다).
 *          좌표는 물리 픽셀이다(대상 왼쪽 위 원점). UI 단위에서 픽셀로의 변환은 칠하는 쪽(`CanvasPainter`)이 한다.
 *          `CanvasQuad` 의 칸은 canvas_quad.hlsli 한 곳에 있다(셰이더 쪽 실제 배치는 쿠킹 리플렉션 stride 와 `CanvasDrawListTest` 의 오프셋 단언이 본다).
 *          언리얼 `FSlateWindowElementList`, Godot canvas item 명령 목록에 해당한다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/Core/RHISurfaceExtent.h"

#include "shared/binding/binding_slots.hlsli"
#include "shared/sprite/canvas_quad.hlsli"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class Texture2D;

    /** @brief 사각형 종류입니다(셰이더 `type`). 값은 `canvas.hlsl` 의 `kCanvasQuad*` 와 같은 정의(binding_slots.hlsli)다. */
    ENUM()
    enum class CanvasQuadType : uint32
    {
        Rect   = SW_CANVAS_QUAD_RECT,   ///< 단색, 둥근 모서리, 테두리(SDF)
        Image  = SW_CANVAS_QUAD_IMAGE,  ///< 텍스처 × 색(둥근 모서리 마스크 가능)
        Glyph  = SW_CANVAS_QUAD_GLYPH,  ///< SDF 글리프(아틀라스 R 채널). 굵게 표시와 외곽선은 임계값을 이동해 만든다.
        Shadow = SW_CANVAS_QUAD_SHADOW, ///< 둥근 상자의 흐린 그림자(SDF)
    };

    /** @brief `CanvasQuad::_flags` 의 비트입니다. 값은 `canvas.hlsl` 의 `kCanvasFlag*` 와 같은 정의(binding_slots.hlsli)다. */
    ENUM( Flags )
    enum class CanvasQuadFlag : uint32
    {
        None              = 0,
        RoundedClip       = SW_CANVAS_FLAG_ROUNDED_CLIP,        ///< `_clipRect` 와 `_params._w`(반지름)로 둥근 자르기를 셰이더가 한다. 사각 자르기는 일괄의 가위가 한다.
        MultiChannelGlyph = SW_CANVAS_FLAG_MULTI_CHANNEL_GLYPH, ///< 글리프 사각형의 아틀라스 페이지가 MSDF(RGBA)다 — 셰이더가 RGB 의 중앙값을 거리값으로 쓴다(아니면 R 채널 하나).
    };

    /**
     * @brief 셰이더가 읽는 사각형 하나입니다. 칸은 셰이더와 함께 컴파일하는 `CanvasQuad`(canvas_quad.hlsli) 하나에 적고 여기서는 물려받는다.
     * @details 정점 셰이더가 `SV_VertexID` 로 모서리 여섯 개를 만들고 `_axis` 로 돌린다(동적 정점 버퍼가 없다). 모양과 둥근 자르기는 픽셀 셰이더의 부호 거리로 처리한다.
     *          별칭이 아니라 물려받는 까닭은 C++ 상수(`kNoTextureSlot`)와 앞 선언(`struct CanvasQuad;`)이다.
     */
    struct CanvasQuad : shadermath::CanvasQuad
    {
        /** @brief 셰이더가 읽는 "텍스처 없음" 번호입니다(GPU 구조 버퍼 칸이라 optional 로 둘 수 없다). `_textureSlot` 의 기본값이다. */
        static constexpr uint32 kNoTextureSlot = constant::InvalidIndex::kUint32;
    };
    static_assert( sizeof( CanvasQuad ) == sizeof( shadermath::CanvasQuad ), "CanvasQuad 는 칸을 더하지 않는다 — 칸은 canvas_quad.hlsli 에 적는다" );

    /**
     * @brief 일괄이 바인딩하는 텍스처 하나입니다. 글리프 아틀라스 페이지 번호, 텍스처 객체, 텍스처 경로 중 하나로 가리킵니다.
     * @details 경로(`_texturePath`)는 게임 스레드가 디바이스 없이 이미지를 가리키는 방법이다. 렌더 스레드의 캔버스 렌더러가 `TextureCache` 로 찾는다
     *          (머티리얼의 텍스처 프로퍼티와 같은 방식). 셋 중 하나만 쓴다(객체, 경로, 아틀라스 페이지 순서로 우선한다).
     */
    struct SW_API CanvasTextureRef
    {
        shared_ptr<const Texture2D> _texture{};                                    ///< 이미지와 9-슬라이스. 패킷이 수명을 잡는다(머티리얼과 같은 규칙).
        hashed_string               _texturePath{};                                ///< 이미지의 에셋 경로(DDS). 렌더 스레드가 찾는다. 텍스처 객체가 없을 때 쓴다.
        uint16                      _atlasPage{ constant::InvalidIndex::kUint16 }; ///< 글리프 아틀라스 페이지(텍스처와 경로가 없을 때)

        /** @brief 같은 텍스처를 가리키면 true 입니다. */
        bool isEqual( const CanvasTextureRef& other ) const;
    };

    /** @brief 대상 하나에 그리는 그리기 목록입니다. */
    struct SW_API CanvasDrawList
    {
        /**
         * @brief 같은 텍스처 그룹(최대 4개)과 같은 가위로 그리는 연속 사각형입니다. 드로우 하나(`drawInstanced( 6, _quadCount )`)로 그립니다.
         * @details 텍스처 수 한도(`kMaxTextureCount`)는 에뮬레이션 백엔드(DX11, GL)가 머티리얼 텍스처 슬롯 t16..t19 에 서수로 바인딩하는 수와 같다 —
         *          셰이더 칸 표(`shaderslot::kCanvasTextureCount`)와 `CanvasDrawList.cpp` 의 static_assert 가 맞춘다(게임이 보는 이 헤더는 셰이더 칸 헤더를 include 하지 않는다).
         *          가위가 바뀌는 지점에서 일괄이 끊긴다(Slate, Dear ImGui, Godot 의 사각 클리핑과 같다).
         */
        struct Batch
        {
            /** @brief 일괄 하나가 묶는 텍스처 수 한도입니다(클래스 설명). */
            static constexpr uint32 kMaxTextureCount = 4;

            CanvasTextureRef _arrTexture[kMaxTextureCount]{};
            RHILogicalRect   _scissor{}; ///< `_bScissor` 일 때만 쓴다(렌더 타깃 논리 픽셀. 렌더러가 `mapLogicalRect` 로 옮긴다).
            uint32           _firstQuad{ 0 };
            uint32           _quadCount{ 0 };
            uint8            _textureCount{ 0 };
            uint8            _bScissor{ SW_FALSE }; ///< 0이면 대상 전체

            /** @brief 가위가 @p scissor 와 같은지입니다(비었으면 "가위 없음" 과 견준다). 가위가 다르면 일괄이 끊긴다. */
            bool hasSameScissor( const optional<RHILogicalRect>& scissor ) const;
            /** @brief 두 일괄의 가위가 같은지입니다. */
            bool hasSameScissor( const Batch& other ) const;
            /** @brief @p texture 를 묶은 칸 번호입니다. 없으면 비어 있다. */
            optional<uint32> findTexture( const CanvasTextureRef& texture ) const;
            /** @brief @p texture 의 칸 번호입니다. 없으면 빈 칸에 넣는다. 칸이 다 찼으면 비어 있고 일괄은 그대로다. */
            optional<uint32> addTexture( const CanvasTextureRef& texture );
        };

        /** @brief 이어 붙일 목록 하나입니다(`assignDrawLists`). */
        struct Source
        {
            const CanvasDrawList* _pList{ nullptr };
            float32               _opacity{ 1.0f }; ///< `appendDrawList` 의 불투명도
        };

        /** @brief 원본 일괄 하나의 사각형을 옮기는 일입니다. 구간이 서로 겹치지 않아 워커가 나눠 한다. 가리키는 값은 `assignDrawLists` 안에서만 유효하다. */
        struct QuadCopy
        {
            const CanvasQuad* _pSourceQuad{ nullptr };
            uint32            _firstQuad{ 0 }; ///< 받는 목록에서의 첫 사각형
            uint32            _quadCount{ 0 };
            float32           _opacity{ 1.0f };
            uint32            _arrTextureSlot[Batch::kMaxTextureCount]{}; ///< 원본의 텍스처 번호 → 받는 일괄의 번호
            uint8             _bRemapTexture{ SW_FALSE };                 ///< 번호가 하나라도 바뀌었다
        };

        vector<CanvasQuad> _listQuad{};
        vector<Batch>      _listBatch{};
        float2             _targetSize{}; ///< 대상 픽셀 크기(칠하는 쪽이 가위를 대상 안으로 자른다. 0이면 자르지 않는다).

        /** @brief 사각형과 일괄을 비웁니다(용량은 남깁니다). */
        void clear();
        /** @brief 그릴 것이 없으면 true 입니다. */
        bool isEmpty() const { return _listQuad.empty(); }
        /**
         * @brief @p source 의 사각형과 일괄을 뒤에 이어 붙입니다(위젯 이미지 캐시에서 프레임 목록으로).
         * @details 첫 일괄은 지금 마지막 일괄과 가위가 같고 텍스처 합이 4개 안이면 합치고(사각형의 텍스처 번호를 다시 매긴다), 아니면 새 일괄로 둔다.
         *          칠하기 도구가 한 목록에 바로 칠한 것과 같은 일괄 수가 된다.
         * @param opacity 붙인 사각형의 색 · 테두리 색 알파에 곱합니다. 위젯 캐시는 불투명도 없이 칠해 두고 붙일 때 곱한다 — 불투명도가 바뀌어도 다시 칠하지 않는다.
         */
        void appendDrawList( const CanvasDrawList& source, float32 opacity = 1.0f );
        /**
         * @brief 지금 내용을 버리고 @p listSource 를 차례로 이어 붙인 것으로 채웁니다(대상 크기는 그대로). 결과는 `clear` 뒤 `appendDrawList` 를 차례로 부른 것과 같습니다.
         * @details 일괄은 이 스레드가 순서대로 합치고, 사각형 복사 · 텍스처 번호 · 불투명도는 작업 풀이 나눠 한다. 사각형 칸은 비우지 않고 크기만 맞춰, 다시 부를 때 덮어쓸 칸을 먼저 초기화하지 않는다.
         * @param inoutListScratch 옮길 일을 담는 다시 쓰는 목록입니다. 나갈 때 비어 있습니다.
         */
        void assignDrawLists( span<const Source> listSource, vector<QuadCopy>& inoutListScratch );
        /** @brief 사각형 바이트와 일괄(텍스처, 가위, 범위), 대상 크기가 같으면 true 입니다. 내용 번호를 증가시킬지 정하는 데 씁니다. */
        bool isSameContent( const CanvasDrawList& other ) const;
    };

    /**
     * @brief 렌더 텍스처 하나에 그리는 목록입니다(월드 공간 UI인 `WidgetComponent` World). 렌더러가 장면 앞에서 그 텍스처를 지우고 그립니다.
     * @details 텍스처는 `TextureCache` 의 렌더 타깃 경로(`rendertarget/...`)라 머티리얼이 같은 경로로 읽는다. 크기는 `_pList->_targetSize` 다.
     */
    struct SW_API CanvasTargetDrawList
    {
        hashed_string                    _targetPath{};         ///< 렌더 텍스처 경로
        shared_ptr<const CanvasDrawList> _pList{};              ///< 늘 있다(만드는 쪽이 채운다). 불변 공유 값이라 프레임마다 목록을 베끼지 않는다(`CanvasFrameData::_pMainOutput` 과 같다). 대상 픽셀 크기는 `_pList->_targetSize` 다.
        float4                           _clearColor{};         ///< 그리기 전에 지우는 색(프리멀티플라이이며 투명이면 0)
        uint64                           _contentRevision{ 0 }; ///< 내용이 바뀔 때만 오른다. 같으면 렌더러가 텍스처를 다시 그리지 않는다(0이면 항상 그린다).
    };

    /**
     * @brief 화면 앵커 하나입니다. 앵커를 가리키는 사각형(`CanvasQuad::_anchor`)은 셰이더가 `_position + 배율 × 사각형 위치` 에 놓습니다.
     * @details 월드 점을 따라가는 화면 마커(`WidgetComponent` Screen)가 쓴다. 마커가 움직여도 사각형은 그대로이고 앵커만 바뀐다.
     *          그래서 게임 스레드가 마커마다 다시 배치하고 칠할 필요가 없고, 렌더러도 사각형 버퍼를 다시 업로드하지 않는다.
     */
    struct CanvasAnchor
    {
        float2  _position{};     ///< 앵커 점(대상 물리 픽셀, 정수로 맞춘다)
        float32 _scale{ 1.0f };  ///< 앵커 점을 기준으로 한 배율(거리 배율)
        float32 _unused{ 0.0f }; ///< 셰이더 float4 의 w(쓰지 않는다)
    };

    /** @brief 마커 기록의 `_flags` 비트입니다. 값은 `canvas_marker.hlsl` 과 같은 정의(binding_slots.hlsli)다. */
    ENUM( Flags )
    enum class CanvasMarkerFlag : uint32
    {
        None  = 0,
        Clamp = SW_CANVAS_MARKER_FLAG_CLAMP, ///< 화면 밖이면 가장자리에 붙인다(끄면 숨긴다)
    };

    /**
     * @brief 컴퓨트가 투영하는 화면 마커 하나의 입력입니다(앵커 번호가 인덱스). 월드 점과 보이기 규칙만 싣는다 — 화면 좌표 · 가시 판정은 `canvas_marker.hlsl` 이 계산한다.
     * @details 기록 하나가 렌더러 쪽 마커 인스턴스 하나다: 마커 ↔ GPU 인스턴스 대응은 앵커 번호(= 구조 버퍼의 앞 원소 번호)이므로 따로 표를 두지 않는다.
     *          `_bActive` 가 0 이면 컴퓨트는 그 앵커를 건드리지 않는다(CPU 가 투영하는 마커이거나 숨긴 마커). 배치는 float4 둘이다(`CanvasMarkerView` 앞 머리 행 뒤에 이어 올린다).
     */
    struct CanvasMarkerRecord
    {
        float3           _worldPosition{};                                   ///< 마커의 월드 기준점입니다(주 씬 컴포넌트 위치 + 월드 오프셋).
        float32          _maxDistance{ 0.0f };                               ///< 이보다 멀면 숨깁니다(0 이면 제한 없음).
        float2           _screenOffset{};                                    ///< 투영한 점에 더하는 UI 단위 오프셋입니다.
        float32          _referenceDistance{ 0.0f };                         ///< 0 보다 크면 거리 배율(`_referenceDistance / 거리`, 뷰의 최소 · 최대로 자른다)을 씁니다.
        uint32           _flags{ 0 };                                        ///< `CanvasMarkerFlag` 비트입니다.
        uint32           _bActive{ 0 };                                      ///< 1 이면 컴퓨트가 이 앵커를 씁니다.
        float3           _worldOffset{};                                     ///< 주 씬 컴포넌트 위치에서 기준점까지의 월드 오프셋입니다. 인스턴스 칸이 있으면 컴퓨트가 인스턴스 변환의 위치에 이것을 더합니다.
        uint32           _primitiveIndex{ constant::InvalidIndex::kUint32 }; ///< 게임 스레드가 적은 마커 오브젝트의 렌더 프리미티브 번호(`PrimitiveRegistry`)입니다. 메시가 주 씬 컴포넌트일 때만 있습니다.
        optional<uint32> _instanceSlot;                                      ///< 패킷을 채울 때 빌더가 푼 GPUScene 인스턴스 칸입니다(`GPUSceneBuilder::findOpaqueInstanceSlot`). 없으면 `_worldPosition` 을 씁니다.
    };

    /** @brief 마커 투영이 한 프레임에 쓰는 공용 값입니다(게임 카메라의 뷰 · 투영과 UI 뷰포트). */
    struct CanvasMarkerView
    {
        float4x4 _viewProjection{};   ///< 행 벡터 규약(`float4::transform`)의 게임 카메라 뷰 · 투영 행렬입니다.
        float3   _cameraPosition{};   ///< 거리 계산용 카메라 월드 위치입니다.
        float2   _viewportSize{};     ///< UI 뷰포트 크기(UI 단위)입니다.
        float32  _uiScale{ 1.0f };    ///< UI 단위 → 물리 픽셀 배율입니다(앵커를 이 배율로 곱해 정수로 맞춘다 — `UIScreenMarkers::publishCanvasAnchors` 와 같은 규칙).
        float32  _edgeMargin{ 0.0f }; ///< 가장자리에 붙일 때 남기는 안쪽 여백(UI 단위)입니다.
        float32  _minClipW{ 0.0f };   ///< 클립 w 가 이보다 작으면 카메라 뒤입니다.
        float32  _minDistanceScale{ 1.0f };
        float32  _maxDistanceScale{ 1.0f };
    };

    /** @brief 한 프레임의 캔버스 전부입니다. 렌더 프레임 패킷이 가지고 있습니다. */
    struct SW_API CanvasFrameData
    {
        /**
         * @brief 주 출력(백버퍼, 게임 뷰 RT, 스크린샷 캡처)에 Present 뒤 그리는 목록입니다. 없으면 nullptr 입니다(`getMainOutput` 은 빈 목록).
         * @details 불변 공유 값이다 — UI 가 칠한 목록(`UICanvasPaintState::getSharedCanvas`)을 포인터로 싣고 베끼지 않는다. 예전에는 내용 번호가 같아도 프레임마다
         *          사각형(144 바이트)을 모두 패킷에 베꼈다. 디버그 그리기 · 테스트 그림을 겹치는 프레임만 사본을 만들어 그 위에 칠한다(`RenderPacketBuilder::populateCanvas`).
         */
        shared_ptr<const CanvasDrawList> _pMainOutput{};
        /**
         * @brief 개발 겹치기 층 목록(`CanvasOverlayLayer::DevOverlay` — 디버그 HUD · 개발 콘솔 · 디버그 드로우)입니다. 없으면 nullptr 입니다(`getDevOverlay` 는 빈 목록).
         * @details 주 출력 목록과 달리 사진 캡처가 읽는 지점 뒤, 화면에 내보내기 직전의 대상(백버퍼)에 그린다(`FrameGraphExecutor::drawDevOverlay`) — 그래서 스크린샷 ·
         *          `<ExpectImage>` 골든에 들지 않는다. 주 출력이 호스트 렌더 타깃(에디터 게임 뷰)이면 그 타깃에 그리지 않고 자기 렌더 텍스처 대상(`kDevOverlayTargetPath`)으로 싣는다 —
         *          에디터가 게임 뷰 위에 겹치고 에디터 UI 캡처는 그 텍스처를 빼고 다시 그린다.
         */
        shared_ptr<const CanvasDrawList> _pDevOverlay{};
        uint64                           _devOverlayRevision{ 0 }; ///< `_pDevOverlay` 내용 번호(사각형 버퍼 서명에 섞는다, 0 이면 모른다)
        vector<CanvasTargetDrawList>     _listTarget{};            ///< 렌더 텍스처 대상 목록(장면 앞에서 그리며 월드 공간 UI 에 해당한다)
        /** @brief 주 출력 사각형의 `_anchor` 가 가리키는 앵커입니다. 프레임마다 바뀌어도 `_contentRevision` 을 증가시키지 않습니다. 렌더러가 앵커 구간만 업로드합니다. */
        vector<CanvasAnchor> _listAnchor{};
        /**
         * @brief 컴퓨트가 투영할 화면 마커 입력입니다(앵커 번호가 인덱스, 비어 있으면 컴퓨트를 돌리지 않는다). 렌더러가 업로드한 뒤 `canvas_marker.hlsl` 이 활성 기록의 앵커 원소를 덮어쓴다.
         * @details 게임 스레드가 월드 점만 싣고(`_listAnchor` 의 CPU 투영을 하지 않는다) 화면 좌표 · 가시 판정은 GPU 가 낸다. 사각형 버퍼는 그대로라 `_contentRevision` 도 올리지 않는다.
         */
        vector<CanvasMarkerRecord> _listMarker{};
        CanvasMarkerView           _markerView{}; ///< `_listMarker` 가 쓰는 공용 값입니다.
        /**
         * @brief 사각형이나 일괄 내용이 바뀔 때만 증가하는 번호입니다. 렌더러는 지난 프레임과 같으면 사각형 버퍼를 다시 업로드하지 않습니다.
         * @details 0은 "모른다" 는 뜻이라 항상 업로드합니다(테스트와 개발 테스트 이미지).
         */
        uint64 _contentRevision{ 0 };
        /**
         * @brief 주 출력에 적용하는 색각 보정 방식입니다(`gv_colorVisionMode`: 0 끔, 1 적색약, 2 녹색약, 3 청색약, color_vision.hlsli).
         * @details UI 는 톤맵 뒤에 그려 톤맵 쪽 보정이 닿지 않으므로 캔버스 셰이더가 직접 적용한다. 렌더 텍스처 대상(월드 위젯)에는 적용하지 않는다.
         *          그 이미지는 장면을 지나 톤맵 쪽 보정을 받는다.
         */
        uint32 _colorVisionMode{ 0 };

        /** @brief 개발 겹치기를 호스트 렌더 타깃 대신 그리는 렌더 텍스처 경로입니다(에디터 게임 뷰가 위에 겹친다). */
        static constexpr const utf8* kDevOverlayTargetPath = "rendertarget/dev_overlay";

        /** @brief 주 출력 목록입니다. 실은 것이 없으면 빈 목록입니다. */
        const CanvasDrawList& getMainOutput() const;
        /** @brief 개발 겹치기 목록입니다(사진 캡처 뒤에 화면에 그린다). 실은 것이 없으면 빈 목록입니다. */
        const CanvasDrawList& getDevOverlay() const;
        /** @brief 비웁니다(용량은 남깁니다. 패킷 재사용이며 `RenderFramePacket::resetForFrame` 이 부릅니다). */
        void clear();
    };
} // namespace sw
