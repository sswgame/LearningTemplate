/**
 * @file PaintColorComponent.h
 * @brief 숨바꼭질의 몸 · 벽 · 소품이 가진 색입니다. 같은 오브젝트의 메시에 칠하고, 붓칠 자국은 캐릭터마다의 색 텍스처로 그립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 붓 자국 하나입니다. 자리와 반지름은 메시 UV(0..1) 단위입니다. 바탕색과 자국을 캔버스로 굽는 함수도 여기 둡니다. */
    REFLECT()
    struct SW_GAME_API PaintStroke
    {
        REFLECT_BODY();

        static constexpr uint32  kCanvasSize = 64; ///< 캔버스 한 변(픽셀)
        static constexpr size_t  kMaxCount   = 96; ///< 한 몸의 자국 상한. 넘으면 가장 오래된 것부터 버린다(복제 크기의 상한이기도 하다)
        static constexpr float32 kMaxRadius  = 0.5f;

        PROPERTY()
        float2 _uv{};
        PROPERTY()
        float32 _radius{ 0.0f };
        PROPERTY()
        float3 _color{};

        bool operator==( const PaintStroke& other ) const { return _radius == other._radius && ( _uv == other._uv && _color == other._color ); }

        /** @brief 보는 방향(몸 기준 요 · 피치, 라디안)이 닿는 몸 표면의 UV 입니다. 캡슐 UV(u=0 이 +X, +Z 쪽으로 증가, v=0 이 위)를 따릅니다. */
        static float2 computeAimUV( float32 localYaw, float32 pitch );
        /** @brief `_radius` 를 0..`kMaxRadius`, UV 를 0..1 로 자릅니다. 유한하지 않으면 false 입니다(바깥 입력 검사). */
        [[nodiscard]] static bool tryNormalize( PaintStroke& inoutStroke );
        /** @brief 캔버스를 RGBA8 `kCanvasSize` x `kCanvasSize` 로 굽습니다. u 는 둘레를 돌아 이어집니다. */
        static void rasterize( const float3& base, const vector<PaintStroke>& listStroke, vector<uint8>& outPixels );
        /** @brief 캔버스 전체의 평균색입니다. */
        static float3 computeMeanColor( const float3& base, const vector<PaintStroke>& listStroke );
    };

    /**
     * @class PaintColorComponent
     * @brief 스포이트가 읽고 칠하기가 쓰는 색입니다. 메시 머티리얼의 색 파라미터를 덮어씁니다. 붓 자국이 있으면 CPU 색 텍스처를 만들어 `_albedoMap` 에 겁니다.
     * @details 언리얼 `UMaterialInstanceDynamic::SetVectorParameterValue` 를 게임 규칙이 부르는 자리입니다. 머티리얼이 늦게 읽혀도 되게 판이 프레임마다 `applyColor` 를 부릅니다.
     *          붓칠하는 몸의 머티리얼은 `_albedoMap` 을 가져야 합니다(`default_material`).
     */
    REFLECT( Category = "Match", DisplayName = "Paint Color", Tooltip = "Color of a hide and seek body, surface or prop; painted on the mesh of the same object" )
    class SW_GAME_API PaintColorComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit PaintColorComponent( GameObject& owner );
        ~PaintColorComponent() override;

        /** @brief 지금 몸에 보이는 색입니다. 붓 자국이 있으면 캔버스 평균색입니다. */
        float3                     getColor() const { return _listStroke.empty() ? _color : _meanColor; }
        const float3&              getBaseColor() const { return _color; }
        const vector<PaintStroke>& getStrokes() const { return _listStroke; }
        /** @brief 몸 전체를 한 색으로 칠합니다. 붓 자국은 지워집니다. */
        void setColor( const float3& color );
        /** @brief 붓 자국 하나를 더합니다. 유한하지 않은 값은 버립니다. */
        void addStroke( PaintStroke stroke );
        /** @brief 바탕색과 자국을 통째로 바꿉니다(복제 · 네트워크 받기). */
        void setPaint( const float3& base, vector<PaintStroke> listStroke );
        /** @brief 메시에 색을 겁니다. 머티리얼이 아직 없으면 아무것도 하지 않습니다. */
        void applyColor();

        FUNCTION( Watch = "Paint.Red", Tooltip = "Red of the paint color on target" )
        float32 getRed() const { return getColor()._x; }
        FUNCTION( Watch = "Paint.Strokes", Tooltip = "Brush strokes painted on target" )
        int32 getStrokeCount() const { return static_cast<int32>( _listStroke.size() ); }

    private:
        void releaseCanvas();

    private:
        PROPERTY( Category = "Paint", DisplayName = "Color", Tooltip = "sRGB color" )
        float3 _color{ 1.0f, 1.0f, 1.0f };
        PROPERTY( DefaultName, Category = "Paint", DisplayName = "Color Parameter", Tooltip = "Vector parameter of the mesh material that takes the color" )
        hashed_string _colorParameter{ MaterialStandardPropertyInfo::makeName( MaterialStandardProperty::BaseColor ) };
        PROPERTY( RuntimeState )
        vector<PaintStroke> _listStroke{};
        PROPERTY( RuntimeState )
        float3 _meanColor{ 1.0f, 1.0f, 1.0f };
        // 텍스처에 구운 것의 사본이다. 상태 복원으로 자국이 바뀌면 달라져 다시 굽는다.
        PROPERTY( Transient )
        vector<PaintStroke> _listBaked{};
        PROPERTY( Transient )
        float3 _bakedBase{};
        PROPERTY( Transient )
        string _canvasPath{};
    };
} // namespace sw
