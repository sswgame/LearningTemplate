// shader-syntax-check: not-standalone — 진입점이 material_shader.hlsli 와 머티리얼 칸을 먼저 둔 뒤 include 한다
/**
 * sprite_common.hlsli — 스프라이트 셰이더(sprite_2d.hlsl · sprite_2d_lit.hlsl · sprite_3d_lit.hlsl)가 함께 쓰는 픽셀 스냅 훅 · 아틀라스 프레임 UV · 텍스처 읽기.
 *
 * 그 셰이더들은 머티리얼 칸 `_uvRect` · `_pointFilter` 와 사용자 보간 칸 `_frameUV` 를 같은 이름으로 둔다. material_shader.hlsli 뒤에 include 한다.
 */

#ifndef SW_ENGINE_SPRITECOMMON_HLSLI
#define SW_ENGINE_SPRITECOMMON_HLSLI

/**
 * @brief 픽셀 스냅: 인스턴스 원점의 X · Y 를 자산 픽셀 격자(1 / PPU)에 붙인다(정점마다가 아니라 원점을 붙여 사각형이 찌그러지지 않는다).
 * @details 그리는 눈은 화면 픽셀 격자에 붙어 있고 배율이 정수라(PixelPerfectCameraComponent) 자산 픽셀이 화면 픽셀 배율 칸에 딱 맞고, 스프라이트끼리 아트 픽셀이 어긋나지 않는다.
 */
float3 computeWorldPositionOffset( VertexContext context )
{
    return context._instance.computePixelSnapOffset();
}

/** @brief 스프라이트 프레임 UV 와 텍스처 읽기입니다. */
struct SpriteFrame
{
    static float2 computeFrameUV( VertexContext context );
    static float4 computeTint( VertexContext context );
    static float2 computeMaterialUV( PixelContext context );
    static float4 sampleTexture( MaterialData material, uint textureIndex, float2 uv );
    static float4 sampleColor( MaterialData material, uint textureIndex, float2 uv, float4 frameRect, bool bPremultiplied );
    static float3 applyFlash( float3 color, float4 flash );
    static float3 applyPaletteSwap( MaterialData material, float3 color );
    static float3 swapColor( float3 color, float3 source, float4 from, float4 to );
};

/**
 * @brief 인스턴스의 UV 사각형(아틀라스 프레임)을 얹은 UV 입니다. 머티리얼의 uvRect 는 픽셀 단계가 그 위에 얹는다(computeMaterialUV).
 * @details 사각형의 UV 는 메시의 것이다(내장 도형 "Sprite", `PrimitiveMeshBuilder.cpp` 의 `createBuiltinSprite`. 양면이고 면마다 u 의 방향이 달라 어느 쪽에서 봐도 뒤집히지 않는다).
 *          위치에서 지어내면(u = x + 0.5) 그 u 는 이 사각형이 보이는 쪽 카메라에서 화면 왼쪽으로 늘어 모든 스프라이트가 좌우로 뒤집힌다.
 *          머티리얼은 픽셀 단계에서만 읽는다(binding.hlsli SW_MATERIAL: 두 단계가 읽으면 GL 이 링크를 거절한다). 둘 다 아핀이라 정점에서 한 것과 픽셀에서 한 것이 같다.
 *          합성은 "머티리얼 사각형 안의 인스턴스 사각형" 이다. 프레임 · 색은 머티리얼 인스턴스가 아니라 인스턴스에 실려 같은 텍스처의 스프라이트가 한 배치로 남는다.
 */
static float2 SpriteFrame::computeFrameUV( VertexContext context )
{
    const float4 frame = context._instance.computeUVRect();
    return context._input._uv * frame.zw + frame.xy;
}

/** @brief 정점 색 × 인스턴스 색입니다. */
static float4 SpriteFrame::computeTint( VertexContext context )
{
    return context._input._color * context._instance.computeTint();
}

/** @brief 머티리얼 uvRect (x=u, y=v, z=폭, w=높이)를 인스턴스 사각형이 이미 들어간 UV 위에 얹습니다. */
static float2 SpriteFrame::computeMaterialUV( PixelContext context )
{
    return context._user._frameUV * context._material._uvRect.zw + context._material._uvRect.xy;
}

/** @brief 점 필터(픽셀 아트)면 텍셀 중심에 붙여 읽어 확대해도 텍셀 경계가 번지지 않는다(유니티 Filter Mode Point · Godot TEXTURE_FILTER_NEAREST). */
static float4 SpriteFrame::sampleTexture( MaterialData material, uint textureIndex, float2 uv )
{
    return ( material._pointFilter != 0u ) ? MaterialTexture::samplePoint( textureIndex, uv ) : MaterialTexture::sampleIndex( textureIndex, uv );
}

/**
 * @brief 곧은(straight) 알파의 스프라이트 색입니다. `_blurRadius`(프레임 크기의 비율)가 0 보다 크면 원판 12 점으로 흐리게 읽는다(시차 겹의 피사계 심도).
 * @details 색은 알파를 곱해 더해 투명 텍셀의 색이 번지지 않고, 읽는 자리는 아틀라스 프레임 안으로 자른다. @p frameRect 는 인스턴스의 UV 사각형이다.
 *          shortcut: 사각형 밖으로는 번지지 않는다. 가장자리에 투명 여백이 없는 그림이 흐려져야 하면 여백을 넣거나 겹을 렌더 타깃에 그려 흐린다.
 */
static float4 SpriteFrame::sampleColor( MaterialData material, uint textureIndex, float2 uv, float4 frameRect, bool bPremultiplied )
{
    float4 color = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    if ( material._blurRadius > 0.0f )
    {
        const float2 size = frameRect.zw * material._uvRect.zw;
        const float2 low  = frameRect.xy * material._uvRect.zw + material._uvRect.xy;
        const float2 high = low + size;
        [unroll] for ( uint tapIndex = 0u; tapIndex < 12u; ++tapIndex )
        {
            // 황금각 나선: 원판에 고르게 퍼진다
            const float  radius = sqrt( ( float( tapIndex ) + 0.5f ) / 12.0f ) * material._blurRadius;
            const float  angle  = float( tapIndex ) * 2.3999632f;
            const float2 offset = float2( cos( angle ), sin( angle ) ) * radius * size;
            const float4 tap    = sampleTexture( material, textureIndex, clamp( uv + offset, low, high ) );
            color += float4( bPremultiplied ? tap.rgb : tap.rgb * tap.a, tap.a );
        }
        color /= 12.0f;
        if ( color.a > 0.0f )
            color.rgb /= color.a;
    }
    else
    {
        color = sampleTexture( material, textureIndex, uv );
        if ( bPremultiplied && color.a > 0.0f )
            color.rgb /= color.a;
    }
    return color;
}

/** @brief 타격 번쩍임: 인스턴스 사용자 값 1(rgb 색 · a 세기)만큼 색을 덮는다. 쓰지 않는 스프라이트는 a 가 0 이다. */
static float3 SpriteFrame::applyFlash( float3 color, float4 flash )
{
    return lerp( color, flash.rgb, saturate( flash.a ) );
}

/** @brief 팔레트 칸 하나: 원본 색 @p source 가 @p from 에서 허용 거리(from.a) 안이면 to.rgb 로 바꿉니다. to.a 가 0 인 칸은 꺼져 있습니다. */
static float3 SpriteFrame::swapColor( float3 color, float3 source, float4 from, float4 to )
{
    const bool bMatched = to.a > 0.0f && distance( source, from.rgb ) <= from.a;
    return bMatched ? to.rgb : color;
}

/**
 * @brief 팔레트 교체(2D 종이 인형 · 진영 색)입니다. 텍스처 색을 칸 넷의 원본 색과 대어 바꿉니다.
 * @details 비교는 늘 텍스처의 원래 색으로 해서 한 칸의 결과가 다음 칸에 다시 잡히지 않는다. 점 필터의 픽셀 아트에서 색이 정확히 맞는다.
 */
static float3 SpriteFrame::applyPaletteSwap( MaterialData material, float3 color )
{
    float3 result = swapColor( color, color, material._swapFrom0, material._swapTo0 );
    result        = swapColor( result, color, material._swapFrom1, material._swapTo1 );
    result        = swapColor( result, color, material._swapFrom2, material._swapTo2 );
    return swapColor( result, color, material._swapFrom3, material._swapTo3 );
}

#endif // SW_ENGINE_SPRITECOMMON_HLSLI
