// 머티리얼 그래프의 노드 묶음입니다. 새 노드는 여기에 한 줄을 더한다 — 컴파일러 · 메뉴 · 검사를 고치지 않는다. 문법은 docs/agents/Rendering.md "머티리얼 그래프".
#include "pch.h"

#include "Dev/Tools/Material/MaterialGraphNodeRegistry.h"

// clang-format off
namespace sw
{
    // 상수
    SW_MATERIAL_GRAPH_NODE( Constant,  "Constant", "", "Out:float=%Value",  "Value:float=0" );
    SW_MATERIAL_GRAPH_NODE( Constant2, "Constant", "", "Out:float2=%Value", "Value:float2=0 0" );
    SW_MATERIAL_GRAPH_NODE( Constant3, "Constant", "", "Out:float3=%Value", "Value:float3=0 0 0" );
    SW_MATERIAL_GRAPH_NODE( Constant4, "Constant", "", "Out:float4=%Value", "Value:float4=0 0 0 1" );

    // 파라미터 — 머티리얼 칸이 되어 `.material` 이 `_base` 로 값만 바꾼다(언리얼 Material Instance).
    SW_MATERIAL_GRAPH_PARAMETER_NODE( ScalarParameter, "Parameter", "", "Out:float=%Parameter", "Parameter:string=_value|Default:float=0|Min:float=0|Max:float=1", "float:Range" );
    SW_MATERIAL_GRAPH_PARAMETER_NODE( VectorParameter, "Parameter", "", "Out:float4=%Parameter|XYZ:float3=$Out.xyz", "Parameter:string=_vector|Default:float4=0 0 0 0", "float4:Float4" );
    SW_MATERIAL_GRAPH_PARAMETER_NODE( ColorParameter,  "Parameter", "", "RGBA:float4=%Parameter|RGB:float3=$RGBA.rgb|A:float=$RGBA.a", "Parameter:string=_color|Default:float4=1 1 1 1", "float4:Color" );

    // 텍스처 — 칸은 바인드리스 번호다. 핀 UV 를 잇지 않으면 메시 UV 를 쓴다.
    SW_MATERIAL_GRAPH_PARAMETER_NODE( TextureSample, "Texture", "UV:float2=context._uv", "RGBA:float4=MaterialTexture::sampleIndex( %Parameter, $UV )|RGB:float3=$RGBA.rgb|R:float=$RGBA.r|G:float=$RGBA.g|B:float=$RGBA.b|A:float=$RGBA.a", "Parameter:string=_texture|SRGB:float=1", "uint:Texture2D" );
    SW_MATERIAL_GRAPH_PARAMETER_NODE( NormalMap,     "Texture", "UV:float2=context._uv|Scale:float=1", "Out:float3=applyNormalMap( %Parameter, $Scale, $UV, context._normal, SW_MATERIAL_GRAPH_TANGENT( context ) )", "Parameter:string=_normalMap|SRGB:float=0", "uint:Texture2D" );
    // 세 축 투영 표본(언리얼 WorldAlignedTexture, Godot Triplanar). Tiling 은 월드 1 m 당 반복 수다.
    SW_MATERIAL_GRAPH_PARAMETER_NODE( TriplanarSample, "Texture", "Position:float3=context._worldPosition|Normal:float3=context._normal|Sharpness:float=4|Tiling:float=1", "RGBA:float4=SurfaceFunction::sampleTriplanar( %Parameter, $Position, $Normal, SurfaceFunction::computeTriplanarWeights( $Normal, $Sharpness ), $Tiling )|RGB:float3=$RGBA.rgb|A:float=$RGBA.a", "Parameter:string=_triplanar|SRGB:float=1", "uint:Texture2D" );
    // 시차 오클루전(언리얼 ParallaxOcclusionMapping 의 Height Ratio · Reference Plane · Min/Max Steps). 낸 UV 를 다른 텍스처 노드의 UV 에 잇는다. 높이 맵은 R 이고 1 이 위다.
    SW_MATERIAL_GRAPH_PARAMETER_NODE( ParallaxOcclusion, "Texture", "UV:float2=context._uv|HeightRatio:float=0.05|ReferencePlane:float=1|MinSteps:float=8|MaxSteps:float=32", "UV:float2=SurfaceFunction::computeParallaxOcclusionUV( %Parameter, $UV, ddx( $UV ), ddy( $UV ), computeTangentView( View::computeToView( context._worldPosition ), context._normal, SW_MATERIAL_GRAPH_TANGENT( context ) ), $HeightRatio, $ReferencePlane, $MinSteps, $MaxSteps )", "Parameter:string=_heightMap|SRGB:float=0", "uint:Texture2D" );
    // 탄젠트 공간 단위 노멀. 출력 Normal 핀은 월드 노멀이라(NormalMap 노드와 같다) BlendNormalRNM 으로 얹은 뒤 TangentToWorld 를 거쳐 잇는다.
    SW_MATERIAL_GRAPH_PARAMETER_NODE( TangentNormalMap, "Texture", "UV:float2=context._uv|Scale:float=1", "Out:float3=normalize( decodeTangentNormal( MaterialTexture::sampleIndex( %Parameter, $UV ), $Scale ) )", "Parameter:string=_detailNormal|SRGB:float=0", "uint:Texture2D" );

    // 문맥
    SW_MATERIAL_GRAPH_NODE( UV,            "Input", "", "Out:float2=context._uv", "" );
    SW_MATERIAL_GRAPH_NODE( Time,          "Input", "", "Out:float=g_SwMaterialTime", "" );
    SW_MATERIAL_GRAPH_NODE( VertexColor,   "Input", "", "Out:float4=context._color", "" );
    SW_MATERIAL_GRAPH_NODE( WorldPosition, "Input", "", "Out:float3=context._worldPosition", "" );
    SW_MATERIAL_GRAPH_NODE( WorldNormal,   "Input", "", "Out:float3=context._normal", "" );
    // 이 픽셀에서 카메라로 가는 단위 방향(언리얼 CameraVector). 카메라 위치 칸은 PassCB 에 없다(View::computeToView 머리말).
    SW_MATERIAL_GRAPH_NODE( CameraVector,   "Input", "", "Out:float3=View::computeToView( context._worldPosition )", "" );
    // UV 는 0..1 화면 좌표, Pixel 은 픽셀 좌표다(언리얼 ScreenPosition 의 ViewportUV · PixelPosition).
    SW_MATERIAL_GRAPH_NODE( ScreenPosition, "Input", "", "Pixel:float2=context._position.xy|UV:float2=$Pixel * g_SourceTexel.xy", "" );
    // 눈의 월드 위치(언리얼 CameraPositionWS). 직교 카메라에서도 눈 자리라 시선 방향은 CameraVector 를 쓴다.
    SW_MATERIAL_GRAPH_NODE( CameraPosition, "Input", "", "Out:float3=g_ViewPosition.xyz", "" );
    // 정점 단계 입력. 노드 식이 `context._user.<칸>` 을 읽으면 컴파일러가 그 보간 칸과 정점 식을 생성물에 적는다(MaterialGraphVaryingInfo). 표 차례가 시맨틱 차례다.
    static constexpr MaterialGraphVaryingInfo kArrVarying[] = {
        { "_objectPosition", "nointerpolation float3", "context._instance._world[3].xyz" }, // 행 벡터 규약이라 넷째 행이 이동이다
        { "_localPosition",  "float3",                 "context._localPosition" },          // 모프 · 스킨이 끝난 로컬 위치
        { "_localNormal",    "float3",                 "context._localNormal" },
    };
    static_assert( SW_COUNT_OF( kArrVarying ) <= MaterialGraphNodeRegistry::kMaxVarying, "material graph varyings exceed TEXCOORD8..TEXCOORD14" );
    span<const MaterialGraphVaryingInfo> MaterialGraphNodeRegistry::getVaryingTable()
    {
        return kArrVarying;
    }
    // 오브젝트 원점의 월드 위치(언리얼 ObjectPositionWS). 픽셀 단계는 인스턴스 버퍼를 읽지 못해(GL 은 두 단계가 구조 버퍼를 읽으면 링크를 거절한다) 보간 칸으로 받는다.
    SW_MATERIAL_GRAPH_NODE( ObjectPosition, "Input", "", "Out:float3=context._user._objectPosition", "" );
    // 오브젝트 공간 위치 · 노멀(언리얼 LocalPosition · PreSkinnedNormal 자리, Godot 정점 함수의 VERTEX · NORMAL). 모프 · 스킨 뒤 값이다.
    SW_MATERIAL_GRAPH_NODE( LocalPosition,  "Input", "", "Out:float3=context._user._localPosition", "" );
    SW_MATERIAL_GRAPH_NODE( LocalNormal,    "Input", "", "Out:float3=normalize( context._user._localNormal )", "" );
    // 이 픽셀의 뷰 깊이(m, 언리얼 PixelDepth). SV_Position.w 는 백엔드마다 뜻이 달라(SPIR-V 는 1/w) 월드 위치를 다시 투영한 클립 w 를 쓴다.
    SW_MATERIAL_GRAPH_NODE( PixelDepth, "Input", "", "Out:float=View::computeViewDepth( context._worldPosition )", "" );
    // 뒤 장면과 가까울수록 0 으로 옅어진다(언리얼 DepthFade). 장면 깊이 사본이 걸린 반투명 패스에서만 뜻이 있고, 없으면 1 이다.
    SW_MATERIAL_GRAPH_NODE( DepthFade, "Input", "FadeDistance:float=1", "Out:float=MaterialGraphDepth::computeDepthFade( context._worldPosition, context._position.xy * g_SourceTexel.xy, $FadeDistance )", "" );

    // 산술
    SW_MATERIAL_GRAPH_NODE( Add,      "Math", "A:any!|B:any!",            "Out:any=$A + $B", "" );
    SW_MATERIAL_GRAPH_NODE( Subtract, "Math", "A:any!|B:any!",            "Out:any=$A - $B", "" );
    SW_MATERIAL_GRAPH_NODE( Multiply, "Math", "A:any!|B:any!",            "Out:any=$A * $B", "" );
    SW_MATERIAL_GRAPH_NODE( Divide,   "Math", "A:any!|B:any!",            "Out:any=$A / $B", "" );
    SW_MATERIAL_GRAPH_NODE( Lerp,     "Math", "A:any!|B:any!|T:float=0.5", "Out:any=lerp( $A, $B, $T )", "" );
    SW_MATERIAL_GRAPH_NODE( Saturate, "Math", "In:any!",                  "Out:any=saturate( $In )", "" );
    SW_MATERIAL_GRAPH_NODE( Power,    "Math", "In:any!|Exponent:float=2", "Out:any=pow( max( $In, 0.0f ), $Exponent )", "" );
    SW_MATERIAL_GRAPH_NODE( Sine,     "Math", "In:any!",                  "Out:any=sin( $In )", "" );
    SW_MATERIAL_GRAPH_NODE( Cosine,   "Math", "In:any!",                  "Out:any=cos( $In )", "" );
    SW_MATERIAL_GRAPH_NODE( Abs,      "Math", "In:any!",                  "Out:any=abs( $In )", "" );
    SW_MATERIAL_GRAPH_NODE( Negate,   "Math", "In:any!",                  "Out:any=-( $In )", "" );
    SW_MATERIAL_GRAPH_NODE( OneMinus, "Math", "In:any!",                  "Out:any=1.0f - $In", "" );
    SW_MATERIAL_GRAPH_NODE( Floor,    "Math", "In:any!",                  "Out:any=floor( $In )", "" );
    SW_MATERIAL_GRAPH_NODE( Ceil,     "Math", "In:any!",                  "Out:any=ceil( $In )", "" );
    SW_MATERIAL_GRAPH_NODE( Round,    "Math", "In:any!",                  "Out:any=round( $In )", "" );
    SW_MATERIAL_GRAPH_NODE( Frac,     "Math", "In:any!",                  "Out:any=frac( $In )", "" );
    SW_MATERIAL_GRAPH_NODE( Sqrt,     "Math", "In:any!",                  "Out:any=sqrt( max( $In, 0.0f ) )", "" ); // 음수는 0 으로 본다(Power 와 같은 규칙, NaN 이 G버퍼로 번지지 않게)
    SW_MATERIAL_GRAPH_NODE( Fmod,     "Math", "A:any!|B:any!",            "Out:any=fmod( $A, $B )", "" );
    SW_MATERIAL_GRAPH_NODE( Atan2,    "Math", "Y:any!|X:any!",            "Out:any=atan2( $Y, $X )", "" );
    SW_MATERIAL_GRAPH_NODE( Exp,      "Math", "In:any!",                  "Out:any=exp( $In )", "" );
    SW_MATERIAL_GRAPH_NODE( Log,      "Math", "In:any!",                  "Out:any=log( max( $In, 1e-6f ) )", "" ); // 0 이하는 아주 작은 양수로 본다(Sqrt 와 같은 규칙)
    SW_MATERIAL_GRAPH_NODE( Sign,     "Math", "In:any!",                  "Out:any=sign( $In )", "" );
    SW_MATERIAL_GRAPH_NODE( Min,      "Math", "A:any!|B:any!",            "Out:any=min( $A, $B )", "" );
    SW_MATERIAL_GRAPH_NODE( Max,      "Math", "A:any!|B:any!",            "Out:any=max( $A, $B )", "" );
    SW_MATERIAL_GRAPH_NODE( Clamp,    "Math", "In:any!|Min:any=0|Max:any=1", "Out:any=clamp( $In, $Min, $Max )", "" );
    SW_MATERIAL_GRAPH_NODE( Step,     "Math", "Edge:any=0.5|In:any!",     "Out:any=step( $Edge, $In )", "" );
    SW_MATERIAL_GRAPH_NODE( SmoothStep, "Math", "Min:any=0|Max:any=1|In:any!", "Out:any=smoothstep( $Min, $Max, $In )", "" );
    // 유니티 Remap 과 같은 식이다. 입력 범위가 0 폭이면 무한이 난다(유니티도 막지 않는다).
    SW_MATERIAL_GRAPH_NODE( Remap,    "Math", "In:any!|InMin:float=0|InMax:float=1|OutMin:float=0|OutMax:float=1", "Out:any=$OutMin + ( $In - $InMin ) * ( ( $OutMax - $OutMin ) / ( $InMax - $InMin ) )", "" );
    // 벡터 분해 · 결합
    SW_MATERIAL_GRAPH_NODE( Split2,   "Vector", "In:float2!", "X:float=$In.x|Y:float=$In.y", "" );
    SW_MATERIAL_GRAPH_NODE( Split3,   "Vector", "In:float3!", "X:float=$In.x|Y:float=$In.y|Z:float=$In.z", "" );
    SW_MATERIAL_GRAPH_NODE( Split4,   "Vector", "In:float4!", "X:float=$In.x|Y:float=$In.y|Z:float=$In.z|W:float=$In.w|XYZ:float3=$In.xyz", "" );
    SW_MATERIAL_GRAPH_NODE( Combine2, "Vector", "X:float=0|Y:float=0", "Out:float2=float2( $X, $Y )", "" );
    SW_MATERIAL_GRAPH_NODE( Combine3, "Vector", "X:float=0|Y:float=0|Z:float=0", "Out:float3=float3( $X, $Y, $Z )", "" );
    SW_MATERIAL_GRAPH_NODE( Combine4, "Vector", "X:float=0|Y:float=0|Z:float=0|W:float=1", "Out:float4=float4( $X, $Y, $Z, $W )", "" );
    SW_MATERIAL_GRAPH_NODE( Dot,       "Vector", "A:any!|B:any!",     "Out:float=dot( $A, $B )", "" );
    SW_MATERIAL_GRAPH_NODE( Cross,     "Vector", "A:float3!|B:float3!", "Out:float3=cross( $A, $B )", "" );
    SW_MATERIAL_GRAPH_NODE( Normalize, "Vector", "In:any!",           "Out:any=normalize( $In )", "" );
    SW_MATERIAL_GRAPH_NODE( Length,    "Vector", "In:any!",           "Out:float=length( $In )", "" );
    SW_MATERIAL_GRAPH_NODE( Distance,  "Vector", "A:any!|B:any!",     "Out:float=distance( $A, $B )", "" );
    SW_MATERIAL_GRAPH_NODE( Reflect,   "Vector", "In:float3!|Normal:float3=context._normal", "Out:float3=reflect( $In, $Normal )", "" );

    // 좌표: UV 를 옮기는 노드(언리얼 Coordinates 묶음의 Panner · Rotator · TexCoord 배율, 유니티 Tiling And Offset).
    SW_MATERIAL_GRAPH_NODE( TilingOffset, "Coordinates", "UV:float2=context._uv|Tiling:float2=1 1|Offset:float2=0 0", "Out:float2=$UV * $Tiling + $Offset", "" );
    SW_MATERIAL_GRAPH_NODE( Panner,       "Coordinates", "UV:float2=context._uv|Speed:float2=0.1 0|Time:float=g_SwMaterialTime", "Out:float2=$UV + $Speed * $Time", "" );
    // 회전은 라디안, 반시계다(유니티 Rotate 의 Radians). 시간으로 돌리려면 Rotation 에 Time × 속도를 잇는다.
    SW_MATERIAL_GRAPH_NODE( Rotator,      "Coordinates", "UV:float2=context._uv|Center:float2=0.5 0.5|Rotation:float=0", "Out:float2=mul( float2x2( cos( $Rotation ), -sin( $Rotation ), sin( $Rotation ), cos( $Rotation ) ), $UV - $Center ) + $Center", "" );
    // 시간으로 넘기는 낱장 그림(언리얼 Flipbook · 유니티 Flipbook). 칸은 왼쪽 위부터 가로로 세고, Speed 는 초당 칸 수다.
    SW_MATERIAL_GRAPH_NODE( Flipbook,     "Coordinates", "UV:float2=context._uv|Columns:float=4|Rows:float=4|Speed:float=8|Time:float=g_SwMaterialTime", "Frame:float=fmod( floor( max( $Time * $Speed, 0.0f ) ), $Columns * $Rows )|UV:float2=( $UV + float2( fmod( $Frame, $Columns ), floor( $Frame / $Columns ) ) ) / float2( $Columns, $Rows )", "" );

    // 표면
    SW_MATERIAL_GRAPH_NODE( Fresnel, "Surface", "Normal:float3=context._normal|Power:float=5", "Out:float=pow( saturate( 1.0f - dot( normalize( $Normal ), View::computeToView( context._worldPosition ) ) ), $Power )", "" );

    // 함수 묶음(material_functions.hlsli: 지형 · 환경 · 장치 셰이더와 같은 식, 언리얼 Material Function 자리). 스칼라 · 벡터를 내는 것만 노드다. 층을 바꾸는 함수(젖음 · 눈 얹기)는 층 파일로 쓴다.
    SW_MATERIAL_GRAPH_NODE( TriplanarWeights, "Surface Function", "Normal:float3=context._normal|Sharpness:float=4", "Out:float3=SurfaceFunction::computeTriplanarWeights( $Normal, $Sharpness )", "" );
    SW_MATERIAL_GRAPH_NODE( ValueNoise,       "Surface Function", "Position:float3=context._worldPosition|Size:float=1", "Out:float=SurfaceFunction::computeValueNoise( $Position / max( $Size, 0.0001f ) )", "" );
    SW_MATERIAL_GRAPH_NODE( GradientNoise,    "Surface Function", "Position:float3=context._worldPosition|Size:float=1", "Out:float=SurfaceFunction::computeGradientNoise( $Position / max( $Size, 0.0001f ) )", "" );
    SW_MATERIAL_GRAPH_NODE( FractalNoise,    "Surface Function", "Position:float3=context._worldPosition|Size:float=1", "Out:float=SurfaceFunction::computeFbm( $Position / max( $Size, 0.0001f ), uint( %Octaves ) )", "Octaves:float=4" );
    SW_MATERIAL_GRAPH_NODE( CellDistance,     "Surface Function", "UV:float2=context._uv|Size:float=0.1", "Nearest:float2=SurfaceFunction::computeCellDistance( $UV / max( $Size, 0.0001f ), 0u )|Edge:float=$Nearest.y", "" );
    SW_MATERIAL_GRAPH_NODE( MacroVariation,   "Surface Function", "Position:float3=context._worldPosition|Size:float=4", "Out:float=SurfaceFunction::computeMacroVariation( $Position, $Size )", "" );
    SW_MATERIAL_GRAPH_NODE( HeightBlend4,     "Surface Function", "Weights:float4!|Heights:float4!|Depth:float=0.2", "Out:float4=SurfaceFunction::blendByHeight4( $Weights, $Heights, $Depth )", "" );
    SW_MATERIAL_GRAPH_NODE( SlopeMask,        "Surface Function", "Normal:float3=context._normal|Low:float=30|High:float=90|Fade:float=6", "Out:float=SurfaceFunction::computeBand( SurfaceFunction::computeSlopeDegrees( $Normal.y ), $Low, $High, $Fade )", "" );
    SW_MATERIAL_GRAPH_NODE( AltitudeMask,     "Surface Function", "Low:float=0|High:float=100|Fade:float=2", "Out:float=SurfaceFunction::computeBand( context._worldPosition.y, $Low, $High, $Fade )", "" );
    SW_MATERIAL_GRAPH_NODE( Veins,            "Surface Function", "Position:float3=context._worldPosition|Size:float=0.4|Sharpness:float=8", "Out:float=SurfaceFunction::computeVeins( $Position, $Size, $Sharpness )", "" );
    SW_MATERIAL_GRAPH_NODE( Stripes,          "Surface Function", "UV:float2=context._uv|Frequency:float=10|Skew:float=0", "Out:float=SurfaceFunction::computeStripes( $UV, $Frequency, $Skew )", "" );
    SW_MATERIAL_GRAPH_NODE( HexEdge,          "Surface Function", "UV:float2=context._uv", "Out:float=SurfaceFunction::computeHexEdge( $UV )", "" );
    SW_MATERIAL_GRAPH_NODE( BumpFromHeight,   "Surface Function", "Height:float!|Strength:float=0.01|Normal:float3=context._normal", "Out:float3=SurfaceFunction::perturbNormalByHeight( $Normal, context._worldPosition, $Height, $Strength )", "" );
    SW_MATERIAL_GRAPH_NODE( EdgeWearMask,     "Surface Function", "Amount:float=0.5|Size:float=0.05", "Out:float=SurfaceFunction::computeEdgeWearMask( context._worldPosition, context._normal, $Amount, $Size )", "" );
    SW_MATERIAL_GRAPH_NODE( RustMask,         "Surface Function", "Amount:float=0.5|Size:float=0.2", "Out:float=SurfaceFunction::computeRustMask( context._worldPosition, context._normal, $Amount, $Size )", "" );
    SW_MATERIAL_GRAPH_NODE( DirtMask,         "Surface Function", "Amount:float=0.5|Size:float=0.2", "Out:float=SurfaceFunction::computeDirtMask( context._worldPosition, context._normal, $Amount, $Size )", "" );
    SW_MATERIAL_GRAPH_NODE( TarnishMask,      "Surface Function", "Amount:float=0.5|Size:float=0.05", "Out:float=SurfaceFunction::computeTarnishMask( context._worldPosition, context._normal, $Amount, $Size )", "" );
    SW_MATERIAL_GRAPH_NODE( PuddleMask,       "Surface Function", "Amount:float=0.5|Size:float=3", "Out:float=SurfaceFunction::computePuddleMask( context._worldPosition, context._normal, $Amount, $Size )", "" );
    SW_MATERIAL_GRAPH_NODE( SnowMask,         "Surface Function", "Amount:float=0.5|SnowLine:float=-100000", "Out:float=SurfaceFunction::computeSnowMask( context._worldPosition, context._normal, $Amount, $SnowLine )", "" );
    // 디테일 맵(유니티 HDRP Detail Map). 알베도는 0.5 가 중립인 곱 섞기, 노멀은 탄젠트 공간 RNM 섞기다.
    SW_MATERIAL_GRAPH_NODE( DetailAlbedo,     "Surface Function", "Albedo:float3!|Detail:float3!|Strength:float=1", "Out:float3=SurfaceFunction::blendDetailAlbedo( $Albedo, $Detail, $Strength )", "" );
    SW_MATERIAL_GRAPH_NODE( BlendNormalRNM,   "Surface Function", "Base:float3!|Detail:float3!", "Out:float3=SurfaceFunction::blendNormalRNM( $Base, $Detail )", "" );
    SW_MATERIAL_GRAPH_NODE( TangentToWorld,   "Surface Function", "In:float3!", "Out:float3=transformTangentNormal( $In, context._normal, SW_MATERIAL_GRAPH_TANGENT( context ) )", "" );
    SW_MATERIAL_GRAPH_NODE( Scanlines,       "Surface Function", "Density:float=40|Speed:float=1", "Out:float=SurfaceFunction::computeScanlines( context._worldPosition, $Density, $Speed, g_SwMaterialTime )", "" );

    // 화면 입력 — 후처리 그래프만 읽는다(등록의 영역 `MaterialGraphNodeDomain::PostProcess`, 다른 그래프는 컴파일러가 DomainMismatch 로 거절한다). post_process_material.hlsli 의 PostProcessInput, 걸린 역할만 값이 있다.
    SW_MATERIAL_GRAPH_POST_PROCESS_NODE( SceneColor,       "UV:float2=context._uv", "Out:float3=PostProcessInput::sampleSceneColor( $UV )" );
    SW_MATERIAL_GRAPH_POST_PROCESS_NODE( SceneDepth,       "UV:float2=context._uv", "Out:float=PostProcessInput::computeLinearDepth( $UV )" );
    SW_MATERIAL_GRAPH_POST_PROCESS_NODE( GBufferAlbedo,    "UV:float2=context._uv", "Out:float3=PostProcessInput::sampleGbufferAlbedo( $UV )" );
    SW_MATERIAL_GRAPH_POST_PROCESS_NODE( GBufferNormal,    "UV:float2=context._uv", "Out:float3=PostProcessInput::sampleGbufferNormal( $UV )" );
    SW_MATERIAL_GRAPH_POST_PROCESS_NODE( GBufferRoughness, "UV:float2=context._uv", "Out:float=PostProcessInput::sampleGbufferRoughness( $UV )" );
    SW_MATERIAL_GRAPH_POST_PROCESS_NODE( GBufferMetallic,  "UV:float2=context._uv", "Out:float=PostProcessInput::sampleGbufferMetallic( $UV )" );

    // 출력 · 하위 그래프 — 역할이 컴파일을 정한다. 출력 핀 이름은 `material_graph.hlsli` 의 `MaterialGraphOutput` 칸과 같다.
    // 앞 여섯 핀은 모든 셰이딩 모델이 받고, 뒤 핀은 그 핀을 읽는 모델에서만 적는다(MaterialGraphCompileResult.cpp kArrOutputPinUse — 언리얼 출력 핀 이름을 따른다).
    static const MaterialGraphNodeKind sw_materialGraphNode_Output{ "Output", "Output",
        "BaseColor:float3!|Metallic:float=0|Roughness:float=0.5|Normal:float3=context._normal|Emissive:float3=0 0 0|Alpha:float=1"
        "|AmbientOcclusion:float=1|Specular:float=0.5|ClearCoat:float=0|ClearCoatRoughness:float=0.1"
        "|SubsurfaceColor:float3=0 0 0|TransmissionColor:float3=0 0 0|TransmissionWrap:float=0.5"
        "|SheenColor:float3=0 0 0|SheenRoughness:float=0.5|Cloth:float=1|Anisotropy:float=0|Tangent:float3=SW_MATERIAL_GRAPH_TANGENT( context ).xyz"
        "|IrisNormal:float3=context._normal|IrisMask:float=0",
        "", "ShadingModel:string=DefaultLit", "", MaterialGraphNodeRole::Output };
    // 후처리 출력 — 화면 색(Color)과 덮임(Opacity, 블렌더블 무게에 곱한다). 핀 이름은 post_process_material_graph.hlsli 의 PostProcessGraphOutput 칸과 같다(언리얼 Post Process 영역의 Emissive Color).
    // 영역이 PostProcess 인 출력 노드가 그래프를 후처리 머티리얼로 만든다(`MaterialGraphCompileResult::isPostProcessGraph`).
    static const MaterialGraphNodeKind sw_materialGraphNode_PostProcessOutput{ "PostProcessOutput", "Output", "Color:float3!|Opacity:float=1", "", "", "", MaterialGraphNodeRole::Output, "", "", MaterialGraphNodeDomain::PostProcess };
    static const MaterialGraphNodeKind sw_materialGraphNode_Subgraph{ "Subgraph", "Subgraph", "", "", "", "", MaterialGraphNodeRole::Subgraph };
    static const MaterialGraphNodeKind sw_materialGraphNode_GraphInput{ "GraphInput", "Subgraph", "", "Out:any=", "Name:string=In|Type:string=float", "", MaterialGraphNodeRole::GraphInput };
    static const MaterialGraphNodeKind sw_materialGraphNode_GraphOutput{ "GraphOutput", "Subgraph", "Value:any!", "", "Name:string=Out", "", MaterialGraphNodeRole::GraphOutput };
    // 층 — 노드 차례대로 출력 위에 쌓는다. 핀 Mask 를 이으면 그 값이, 아니면 MaskChannel(None · R · G · B · A, 칸 _layerMask 의 채널)이 마스크다. Weight 는 칸 _<노드>Weight 의 기본값이다.
    static const MaterialGraphNodeKind sw_materialGraphNode_Layer{ "Layer", "Layer", "Mask:float", "", "MaskChannel:string=None|Weight:float=1", "", MaterialGraphNodeRole::Layer };
    // 손으로 쓴 HLSL — 핀은 값 Inputs(입력 핀 선언 글, `|` 로 나눈다)와 Output(float · float2 · float3 · float4)이 정한다. 출력 핀은 Out 하나다.
    // Custom 은 Body 를 함수 본문으로 펼친다(언리얼 Custom 노드, 유니티 Custom Function 의 String 모드). 본문은 입력 이름과 context(PixelContext)를 읽는다.
    static const MaterialGraphNodeKind sw_materialGraphNode_Custom{ "Custom", "Custom", "", "", "Inputs:string=|Output:string=float3|Body:string=return float3( 1.0f, 1.0f, 1.0f );", "", MaterialGraphNodeRole::Custom };
    // CustomFunction 은 File(shaders 폴더 아래 .hlsli)을 붙여 넣고 Function 을 입력 차례대로 부른다(유니티 Custom Function 의 File 모드).
    static const MaterialGraphNodeKind sw_materialGraphNode_CustomFunction{ "CustomFunction", "Custom", "", "", "File:string=|Function:string=|Inputs:string=|Output:string=float3", "", MaterialGraphNodeRole::Custom };
} // namespace sw
// clang-format on
