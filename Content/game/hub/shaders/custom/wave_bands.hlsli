/**
 * wave_bands.hlsli — 머티리얼 그래프 견본(materials/matgraph/custom_nodes)이 쓰는 손으로 쓴 함수입니다.
 * CustomFunction 노드와 팩 노드 HeightTint(materials/matgraph/playground.matnodes.xml)가 이 파일을 생성 셰이더에 붙여 넣는다. #include 는 쓰지 못한다.
 */

#ifndef SW_PLAYGROUND_WAVEBANDS_HLSLI
#define SW_PLAYGROUND_WAVEBANDS_HLSLI

/** UV 의 가로 방향으로 0 ~ 1 을 오가는 띠입니다. frequency 는 한 UV 에 드는 띠의 수입니다. */
float computeWaveBands( float2 uv, float frequency )
{
    return 0.5f + 0.5f * sin( uv.x * frequency * 6.2831853f );
}

/** 높이(0 ~ 1)가 높을수록 밝게 칠합니다. */
float3 tintByHeight( float3 color, float height )
{
    return color * lerp( 0.6f, 1.2f, saturate( height ) );
}

#endif // SW_PLAYGROUND_WAVEBANDS_HLSLI
