/**
 * @file SurfaceDeformGrid.h
 * @brief 표면 변형 층의 높이 격자입니다 — 한 변이 `extent` m 인 정사각 창을 `resolution` 칸으로 나눠 칸마다 지면 기준 높이(m)와 메워지는 속도를 듭니다.
 * @details 도장(`SurfaceStampDef`)을 찍으면 꺼지는 칸은 더 깊은 쪽, 솟는 칸은 꺼지지 않은 칸에서만 더 높은 쪽을 남긴다(발자국 위의 다른 발자국 테두리가 자국을
 *          메우지 않는다). 칸은 마지막으로 바꾼 도장의 속도로 0 을 향해 메워진다. 창은 월드에 칸 단위로 붙어 있고, 옮기면 겹치는 칸의 내용을 그대로 민다.
 *          바뀐 타일만 텍스처로 보낸다(`collectDirtyRects` · `writeTexels`) — 자국이 없는 칸은 일하지 않는다.
 *          칸마다 젖음(0..1)도 든다 — 물에서 나온 발이 마른 땅에 남기는 젖은 발자국(`applyWetPrint`)이고, 칸마다의 마르는 속도로 0 을 향해 마른다.
 *          높이와 같은 창 · 같은 텍스처의 다른 채널이라 창을 옮기거나 칸을 보낼 때 함께 간다(언리얼 RVT 의 채널 하나 · 유니티 CustomRenderTexture 채널 자리).
 *          텍스처 인코딩(RGBA8): R = 1 - 꺼짐 / 범위, G = 1 - 솟음 / 범위, B = 1 - 젖음, A = 1. 흰색이 평평 · 마름이라, 텍스처가 아직 없거나 흰색으로 읽히는 자리가 땅을 옮기지 않는다
 *          (`surface_deform_layer.hlsli` 가 높이 = (R - G) × 범위, 젖음 = 1 - B 로 푼다). 엔진 · 셰이더 밖에 기대는 것이 없어 테스트가 바로 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct GridTopology;
    struct SurfaceStampDef;

    /**
     * @class SurfaceDeformGrid
     * @brief 표면 변형 층의 CPU 높이 격자입니다(파일 머리말 참고).
     */
    REFLECT( DevOnly )
    class SW_API SurfaceDeformGrid
    {
    public:
        REFLECT_BODY( DevOnly );
        /** @brief 칸 사각형(시작 포함, 끝 제외)입니다. */
        struct TexelRect
        {
            uint32 _minX{ 0 };
            uint32 _minZ{ 0 };
            uint32 _maxX{ 0 };
            uint32 _maxZ{ 0 };

            bool   isEmpty() const { return _maxX <= _minX || _maxZ <= _minZ; }
            uint32 getWidth() const { return _maxX - _minX; }
            uint32 getHeight() const { return _maxZ - _minZ; }
        };

        /** @brief 다시 보낼 곳과 자국이 남은 곳을 적는 타일 한 변(칸)입니다 — 멀리 떨어진 자국 사이의 칸은 보내지도 메우며 읽지도 않는다. */
        static constexpr uint32 kDirtyTileSize = 32;

        SurfaceDeformGrid();

        /** @brief 격자를 @p resolution 칸 · 한 변 @p extent m 로 비우고 창을 @p centerX · @p centerZ 둘레에 둡니다. 모두 다시 보낼 칸이 된다. */
        void reset( uint32 resolution, float32 extent, float32 centerX, float32 centerZ );
        /** @brief `reset` 을 했는지입니다. */
        bool isReady() const { return _resolution > 0; }

        /**
         * @brief 창의 중심을 @p centerX · @p centerZ 가까이(칸 단위)로 옮깁니다. 겹치는 칸의 내용을 밀고, 벗어나는 자국은 보관하고, 새로 들어온 칸은 보관해 둔 자국이 있으면
         *        그동안 메워진 만큼을 빼고 되살립니다(없으면 평평). 옮겼으면 true 입니다.
         * @details 창이 움직이면 텍스처 전부를 다시 보내므로 부르는 쪽이 문턱을 둔다(`SurfaceDeformSubsystem` — 창 너비의 일부만큼 벗어났을 때).
         */
        bool recenter( float32 centerX, float32 centerZ );
        /** @brief 창 밖 자국을 보관할 바이트 예산입니다(0 = 버린다). 넘치면 가장 오래전에 벗어난 타일부터 버립니다. `reset` 은 보관분을 비우고 예산은 둡니다. */
        void setStoreByteBudget( uint32 byteCount ) { _storeByteBudget = byteCount; }
        /** @brief 칸의 내용은 그대로 두고 칸의 월드 자리만 옮깁니다(월드 원점 이동). 칸 단위로 옮겨 자국이 반 칸까지 어긋난다. */
        void applyWorldOffset( float32 deltaX, float32 deltaZ );

        /**
         * @brief 도장 @p def 를 월드 (@p centerX, @p centerZ) 에 요 @p yaw(라디안, +Z 앞)로 찍습니다. 창 밖 칸은 버린다.
         * @param length Trail 이 두 점 사이에 찍힐 때의 길이(m, 0 = 도장의 길이)
         * @param phase  Funnel 홈의 회전(라디안)
         */
        void applyStamp( const SurfaceStampDef& def, float32 centerX, float32 centerZ, float32 yaw, float32 length, float32 phase );
        /**
         * @brief 월드 (@p centerX, @p centerZ) 에 요 @p yaw 로 타원(너비 × 길이 @p size, m) 젖은 자국을 찍습니다. 칸의 젖음은 더 젖은 쪽이 남고, 마르는 속도는 이번 자국의 것이 된다.
         * @param wetness  자국 가운데의 젖음(0..1) — 가장자리로 갈수록 줄어든다
         * @param drySpeed 마르는 속도(젖음/초, 0 보다 커야 영영 남지 않는다)
         */
        void applyWetPrint( float32 centerX, float32 centerZ, float32 yaw, const float2& size, float32 wetness, float32 drySpeed );
        /**
         * @brief 칸마다 0 을 향해 (메워지는 속도 × @p deltaTime) 만큼 메우고, 젖음은 (마르는 속도 × @p deltaTime) 만큼 말립니다.
         * @details 자국이 남은 타일(`_listActiveTile`)만 읽는다 — 비용이 창 넓이나 자국을 감싸는 사각형이 아니라 자국이 있는 타일 수를 따른다(멀리 떨어진 발자국 둘 사이를 훑지 않는다).
         *          타일 행을 작업 풀이 나눠 돌고 결과는 나누는 방법과 무관하다.
         */
        void fill( float32 deltaTime );

        /** @brief 월드 (@p x, @p z) 가 든 칸의 높이(m, 음수 = 꺼짐)입니다. 창 밖은 0 이다. */
        float32 getHeightAt( float32 x, float32 z ) const;
        /** @brief 월드 (@p x, @p z) 가 든 칸의 젖음(0..1)입니다. 창 밖은 0 이다. */
        float32 getWetnessAt( float32 x, float32 z ) const;
        /** @brief 젖음이 0 이 아닌 칸 수입니다. */
        uint32 countWetTexels() const;
        /** @brief 월드 (@p centerX, @p centerZ) 둘레 한 변 2 × @p halfSize 정사각형 안에서 가장 깊은 꺼짐(m, 0 이상)입니다(창 밖 칸은 0). */
        float32 computeMaxDepthNear( float32 centerX, float32 centerZ, float32 halfSize ) const;

        /** @brief 텍스처로 보낼 칸이 있는지입니다. */
        bool hasDirtyRect() const;
        /** @brief 보낼 타일들을 사각형으로 묶어 @p outListRect 에 채웁니다(이어진 타일은 한 사각형). */
        void collectDirtyRects( vector<TexelRect>& outListRect ) const;
        /** @brief 보낼 칸을 비웁니다(보낸 뒤). */
        void clearDirtyRect();
        /**
         * @brief @p rect 칸들을 RGBA8 로 씁니다(행은 z, 열은 x — 파일 머리말의 인코딩). @p depthRange(m) 를 넘는 높이는 범위에 붙는다.
         * @param outListByte 크기를 @p rect 에 맞춰 다시 채운다
         */
        void writeTexels( const TexelRect& rect, float32 depthRange, vector<uint8>& outListByte ) const;

        uint32  getResolution() const { return _resolution; }
        float32 getExtent() const { return _extent; }
        float32 getTexelSize() const { return _texelSize; }
        /** @brief 창의 최소 모서리(월드 x, z)입니다. */
        float2 getOrigin() const;

        /** @brief 칸 하나입니다. 네 값을 늘 함께 비우고 · 옮기고 · 메운다(테스트가 칸 목록을 `readReference` 로 읽으려고 이름을 쓴다). */
        struct Texel
        {
            float32 _height{ 0.0f };    ///< 지면 기준 높이(m)
            float32 _fillSpeed{ 0.0f }; ///< 마지막으로 바꾼 도장의 메워지는 속도(m/s)
            float32 _wet{ 0.0f };       ///< 젖음(0..1)
            float32 _drySpeed{ 0.0f };  ///< 마지막으로 적신 자국의 마르는 속도(젖음/초)

            /** @brief 자국(높이 · 젖음)이 남았는지입니다. */
            bool isMarked() const { return _height != 0.0f || _wet > 0.0f; }
            /** @brief @p seconds 만큼 메우고 말립니다. */
            void advance( float32 seconds );
        };

    private:
        /** @brief 메우기 한 번의 작업입니다(정의는 .cpp). */
        struct FillJob;

        /** @brief 창 밖에 보관한 칸 하나를 줄인 꼴입니다(10 바이트). */
        struct StoredTexel
        {
            uint16 _cell{ 0 };      ///< 타일 안 번호(z × `kDirtyTileSize` + x)
            int16  _height{ 0 };    ///< mm
            uint16 _fillSpeed{ 0 }; ///< 0.1 mm/s
            uint16 _wet{ 0 };       ///< 1/1000
            uint16 _drySpeed{ 0 };  ///< 1/1000 /s
        };

        /** @brief 보관 타일 하나입니다(`kDirtyTileSize` 칸 정사각). 자국 있는 칸만 듭니다. */
        struct StoredTile
        {
            vector<StoredTexel> _listTexel{};
            float64             _time{ 0.0 }; ///< `_listTexel` 값의 기준 시각(`_clock`)
            int32               _tileX{ 0 };
            int32               _tileZ{ 0 };
        };

        static StoredTexel encodeTexel( uint16 cell, const Texel& texel );
        static Texel       decodeTexel( const StoredTexel& stored );
        /** @brief 창을 벗어난 칸(월드 칸 @p cellX · @p cellZ)을 보관합니다. @p inoutLastTile 은 직전 타일 번호라 같은 타일이 이어지면 찾지 않는다. */
        void storeTexel( int32 cellX, int32 cellZ, const Texel& texel, uint32& inoutLastTile );
        /** @brief 보관한 칸 중 창 안에 든 것을 흐른 시간만큼 메워 되살리고, 채운 칸의 타일을 자국이 남은 타일로 적습니다. */
        void restoreStoredTexels();
        /** @brief 예산을 넘는 만큼 가장 오래된 타일을 버립니다. */
        void trimStore();

        /** @brief 도장이 바꾼 사각형 @p rect 에 걸친 타일을 자국이 남은 타일이자 보낼 타일로 적습니다. */
        void markStamped( const TexelRect& rect );
        /** @brief 자국을 옮겨 놓은 칸 (@p x, @p z) 의 타일을 자국이 남은 타일로 적습니다. */
        void markActiveAt( uint32 x, uint32 z );
        /** @brief 타일 (@p tileX, @p tileZ) 의 칸 사각형입니다(격자 끝에서 잘린다). */
        TexelRect getTileRect( uint32 tileX, uint32 tileZ ) const;
        /** @brief 격자 한 변의 타일 수입니다. */
        uint32 getTileCount() const { return ( _resolution + kDirtyTileSize - 1 ) / kDirtyTileSize; }
        /** @brief 월드 x(또는 z)를 월드 칸 번호로 바꿉니다(칸 경계는 텍셀 크기의 배수). */
        int32 toWorldCell( float32 world ) const;
        /** @brief 칸 격자(`_resolution` × `_resolution`)입니다. */
        GridTopology getTopology() const;
        /** @brief 칸 (@p x, @p z) 의 배열 번호입니다. 창 밖이면 단언한다(`GridTopology::toIndex`). */
        uint32 toIndex( uint32 x, uint32 z ) const;
        /** @brief 월드 (@p x, @p z) 가 든 칸 번호입니다. 창 밖이면 false 입니다. */
        [[nodiscard]] bool findIndexAt( float32 x, float32 z, uint32& outIndex ) const;
        /** @brief 월드 (@p centerX, @p centerZ) 둘레 @p reach m 를 덮는 창 안 칸 사각형입니다. 창과 겹치지 않으면 빈 사각형입니다. */
        TexelRect computeReachRect( float32 centerX, float32 centerZ, float32 reach ) const;

    private:
        PROPERTY( Transient )
        vector<Texel> _listTexel;
        uint32        _resolution;
        float32       _extent;
        float32       _texelSize;
        int32         _originCellX; ///< 창의 최소 모서리가 든 월드 칸
        int32         _originCellZ;
        PROPERTY( Transient )
        vector<uint8>      _listActiveTile; ///< 타일마다 자국(높이 · 젖음)이 남은 칸이 있을 수 있는지(행은 z). 자국을 두는 곳이 켜고 메우기가 다 메워진 타일을 끈다 — 꺼진 타일에는 자국이 없다
        vector<uint8>      _listDirtyTile;  ///< 타일마다 지난번 보낸 뒤 바뀌었는지(행은 z)
        vector<StoredTile> _listStoredTile;
        float64            _clock;       ///< `fill` 이 흘린 시간(s)
        int32              _storeShiftX; ///< 보관 칸 번호 + 이 값 = 월드 칸(원점 이동)
        int32              _storeShiftZ;
        uint32             _storedTexelCount;
        uint32             _storeByteBudget;
    };
} // namespace sw
