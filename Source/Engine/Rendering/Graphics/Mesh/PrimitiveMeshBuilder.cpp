#include "pch.h"

#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/AssetCache.h"
#include "Engine/Data/Asset/Cache/BuiltInAssetCacheRegistration.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/Mesh/MeshTangentBuilder.h"

namespace sw
{
    namespace
    {
        constexpr float32 kTriangleCornerCount   = 3.0f;  ///< 무게중심은 세 꼭짓점의 평균이다
        constexpr float32 kPrimitiveShadeAmbient = 0.45f; ///< 내장 도형의 정점 색(가짜 조명)
        constexpr float32 kPrimitiveShadeDiffuse = 0.55f;
        constexpr float32 kPrimitiveLightX       = 0.35f;
        constexpr float32 kPrimitiveLightY       = 0.85f;
        constexpr float32 kPrimitiveLightZ       = 0.40f;
        constexpr float32 kPrimitiveTintBase     = 0.55f;
        constexpr float32 kPrimitiveTintRange    = 0.45f;
        constexpr float32 kCapsuleCapVSpan       = 0.25f; ///< 캡슐 UV 의 v 는 반구 둘이 1/4 씩, 원통이 가운데 절반을 쓴다
        constexpr float32 kCapsuleLowerCapV      = 0.75f;
        constexpr int32   kCubeVertexCount       = 36;
        constexpr int32   kRevolvedVertexReserve = 12; ///< 마디 하나가 내는 정점 수(삼각형 넷)
        constexpr float32 kCheckerDarkTone       = 0.52f;
        constexpr float32 kCheckerLightTone      = 0.72f;
        constexpr float32 kCheckerBlueTint       = 1.05f;
        constexpr uint32  kGrassSeed             = 0x2545F491u; ///< 고정 씨앗 — 포기 모양이 실행마다 같다
        constexpr float32 kGrassRadius           = 0.22f;
        constexpr float32 kGrassHeightRange      = 0.3f;
        constexpr float32 kGrassWidthBase        = 0.05f;
        constexpr float32 kGrassWidthRange       = 0.03f;
        constexpr float32 kGrassLeanBase         = 0.08f;
        constexpr float32 kGrassLeanRange        = 0.18f;
        constexpr float32 kGrassNormalTilt       = 0.35f;

        // 생성기는 정점을 `MeshBuildVertex`(위치 · 노멀 · UV 가 같이 다닌다)로 다룬다. 셋을 따로 넘기면 감김을 바로잡느라 맞바꿀 때 하나를 빠뜨려
        // 노멀이나 UV 만 짝이 어긋난다. 색은 `makeShadedVertex` 가 노멀에서 뽑으므로 생성기 정점의 색 칸은 읽지 않는다.

        /** @brief 생성기 정점을 RHI 정점으로 바꿉니다. 색은 노멀에서 뽑아 곡면이 단색 덩어리로 보이지 않게 합니다. */
        MeshVertex makeShadedVertex( const MeshBuildVertex& source )
        {
            // 축마다 다른 밝기를 주어 곡면이 단색 덩어리로 보이지 않게 한다(큐브의 면별 색과 같은 목적).
            const float32 shade =
                kPrimitiveShadeAmbient + kPrimitiveShadeDiffuse * MathUtil::max( 0.0f, source._normal.dot( float3{ kPrimitiveLightX, kPrimitiveLightY, kPrimitiveLightZ }.normalized() ) );
            const float4 color{ shade * ( kPrimitiveTintBase + kPrimitiveTintRange * MathUtil::abs( source._normal._x ) ), shade * ( kPrimitiveTintBase + kPrimitiveTintRange * MathUtil::abs( source._normal._y ) ),
                                shade * ( kPrimitiveTintBase + kPrimitiveTintRange * MathUtil::abs( source._normal._z ) ), 1.0f };
            return MeshVertex::make( source._position, source._normal, source._uv, color );
        }

        /**
         * @brief 삼각형 하나를 바깥을 향하도록 넣습니다. 감김이 반대면 두 정점을 맞바꿉니다.
         * @details 감김이 뒤집힌 면은 후면 컬링에 걸려 화면에서 그냥 사라집니다. 그림으로는
         *          "안 그려진다" 로만 보여서 렌더러 버그로 오인하기 쉽습니다. 손으로 맞추는 대신 여기서 바로잡습니다.
         *          맞바꿀 때 노멀 · UV 가 위치와 같이 따라갑니다. `MeshBuildVertex` 로 묶어 둔 이유입니다.
         * @warning 원점 중심 볼록 도형에서만 맞는 판정입니다. 삼각형 중심이 곧 바깥 방향이라는 가정을
         *          씁니다. 오목하거나 원점을 품지 않는 기하를 넣으려면 이 함수를 쓰면 안 됩니다.
         */
        void appendTriangle( vector<MeshVertex>& outList, const MeshBuildVertex& a, const MeshBuildVertex& b, const MeshBuildVertex& c )
        {
            const float3 faceNormal = ( b._position - a._position ).cross( c._position - a._position );
            if ( faceNormal.getLengthSquared() <= MathUtil::kEpsilon )
                return; // 면적 0. 극에서 접힌 자리다. 넣어 봐야 그려지지 않는다.

            const float3 centroid = ( a._position + b._position + c._position ) * ( 1.0f / kTriangleCornerCount );
            const bool   bOutward = faceNormal.normalized().dot( centroid ) > 0.0f;

            outList.push_back( makeShadedVertex( a ) );
            outList.push_back( makeShadedVertex( bOutward ? b : c ) );
            outList.push_back( makeShadedVertex( bOutward ? c : b ) );
        }

        /**
         * @brief 축에 가장 가까운 평면에 UV 를 펼칩니다. 평평한 면(큐브 면 · 뚜껑) 전용입니다.
         * @note 원점 중심 단위 도형(범위 [-0.5, 0.5])을 전제로 0..1 로 맞춥니다. 곡면은 이 함수를
         *       쓰지 않습니다. 구 · 실린더 옆면은 각도 · 높이를 그대로 쓰는 편이 훨씬 고르게 펼쳐집니다.
         */
        float2 planarUV( const float3& position, const float3& normal )
        {
            const float3 axis{ MathUtil::abs( normal._x ), MathUtil::abs( normal._y ), MathUtil::abs( normal._z ) };
            if ( axis._x >= axis._y && axis._x >= axis._z )
                return float2{ position._z + 0.5f, 0.5f - position._y };
            if ( axis._y >= axis._x && axis._y >= axis._z )
                return float2{ position._x + 0.5f, position._z + 0.5f };
            return float2{ position._x + 0.5f, 0.5f - position._y };
        }

        /**
         * @brief 평평한 삼각형 하나를 넣습니다. 면 노멀을 셋이 나눠 갖고 UV 는 그 면에 펼칩니다.
         * @details 큐브 면 · 실린더 뚜껑 · 원뿔 밑면처럼 실제로 평평한 곳에 씁니다. 곡면에 쓰면
         *          면마다 노멀이 뚝뚝 끊겨 각져 보입니다.
         */
        void appendFlatTriangle( vector<MeshVertex>& outList, const float3& a, const float3& b, const float3& c )
        {
            float3 normal = ( b - a ).cross( c - a );
            if ( normal.getLengthSquared() <= MathUtil::kEpsilon )
                return;

            normal                  = normal.normalized();
            const float3 centroid   = ( a + b + c ) * ( 1.0f / kTriangleCornerCount );
            const float3 faceNormal = ( normal.dot( centroid ) > 0.0f ) ? normal : ( normal * -1.0f );

            appendTriangle( outList, MeshBuildVertex{ a, faceNormal, planarUV( a, faceNormal ) },
                            MeshBuildVertex{ b, faceNormal, planarUV( b, faceNormal ) },
                            MeshBuildVertex{ c, faceNormal, planarUV( c, faceNormal ) } );
        }

        /** @brief 원점 중심 도형의 바깥 방향입니다. 길이가 0 이면 +Y 로 둡니다(극에서만 생깁니다). */
        float3 radialNormal( const float3& position )
        {
            return ( position.getLengthSquared() > MathUtil::kEpsilon ) ? position.normalized() : float3::Up;
        }

        /** @brief 둘레 각도입니다. */
        float32 sliceAngle( uint32 slice, uint32 sliceCount )
        {
            return 2.0f * MathUtil::kPi * static_cast<float32>( slice ) / static_cast<float32>( sliceCount );
        }

        /** @brief 둘레를 도는 도형의 UV 입니다. u 는 각도 비율, v 는 부르는 쪽이 줍니다(높이 · 극각). */
        float2 revolvedUV( uint32 slice, uint32 sliceCount, float32 v )
        {
            return float2{ static_cast<float32>( slice ) / static_cast<float32>( sliceCount ), v };
        }

        /** @brief 회전체 옆면 한 조각의 네 꼭짓점입니다. 원통과 캡슐의 몸통이 같은 조각입니다. */
        struct RevolvedQuad
        {
            float3 _lower0;
            float3 _lower1;
            float3 _upper0;
            float3 _upper1;
        };

        RevolvedQuad makeRevolvedQuad( uint32 slice, uint32 sliceCount, float32 radius, float32 halfY )
        {
            const float32 angleStart = sliceAngle( slice, sliceCount );
            const float32 angleEnd   = sliceAngle( slice + 1, sliceCount );
            RevolvedQuad  quad{};
            quad._lower0 = float3{ radius * MathUtil::cos( angleStart ), -halfY, radius * MathUtil::sin( angleStart ) };
            quad._lower1 = float3{ radius * MathUtil::cos( angleEnd ), -halfY, radius * MathUtil::sin( angleEnd ) };
            quad._upper0 = float3{ quad._lower0._x, halfY, quad._lower0._z };
            quad._upper1 = float3{ quad._lower1._x, halfY, quad._lower1._z };
            return quad;
        }

        /** @brief 옆면 조각을 두 삼각형으로 냅니다. 노멀은 축을 뺀 방사 방향입니다. 위치를 그대로 정규화하면 위아래로 기웁니다. */
        void appendRevolvedSide( vector<MeshVertex>& outList, const RevolvedQuad& quad, uint32 slice, uint32 sliceCount, float32 vUpper, float32 vLower )
        {
            const float3          side0 = float3{ quad._lower0._x, 0.0f, quad._lower0._z }.normalized();
            const float3          side1 = float3{ quad._lower1._x, 0.0f, quad._lower1._z }.normalized();
            const MeshBuildVertex sideLower0{ quad._lower0, side0, revolvedUV( slice, sliceCount, vLower ) };
            const MeshBuildVertex sideLower1{ quad._lower1, side1, revolvedUV( slice + 1, sliceCount, vLower ) };
            const MeshBuildVertex sideUpper0{ quad._upper0, side0, revolvedUV( slice, sliceCount, vUpper ) };
            const MeshBuildVertex sideUpper1{ quad._upper1, side1, revolvedUV( slice + 1, sliceCount, vUpper ) };
            appendTriangle( outList, sideLower0, sideUpper0, sideLower1 );
            appendTriangle( outList, sideLower1, sideUpper0, sideUpper1 );
        }

        /** @brief 구의 (stack, slice) 꼭짓점입니다. UV 는 위도 · 경도 그대로 편다. 구에 평면 투영을 쓰면 극 근처가 뭉개진다. */
        MeshBuildVertex makeSphereVertex( uint32 stack, uint32 slice, uint32 stackCount, uint32 sliceCount, float32 radius )
        {
            const float32 phi      = MathUtil::kPi * static_cast<float32>( stack ) / static_cast<float32>( stackCount );
            const float32 theta    = sliceAngle( slice, sliceCount );
            const float3  position = float3{ radius * MathUtil::sin( phi ) * MathUtil::cos( theta ),
                                             radius * MathUtil::cos( phi ),
                                             radius * MathUtil::sin( phi ) * MathUtil::sin( theta ) };
            const float32 v        = static_cast<float32>( stack ) / static_cast<float32>( stackCount );
            return MeshBuildVertex{ position, radialNormal( position ), revolvedUV( slice, sliceCount, v ) };
        }

        /** @brief 캡슐 반구를 짓는 데 필요한 모양입니다. */
        struct CapsuleShape
        {
            uint32  _stackCount;
            uint32  _sliceCount;
            float32 _radius;
            float32 _halfY;
        };

        /**
         * @brief 캡슐 반구의 (stack, slice) 꼭짓점입니다. 반구는 중심을 ±halfY 로 옮긴 구면이다.
         * @details 노멀은 그 반구의 중심(0, ±halfY, 0) 기준 방향이다. 원점 기준으로 잡으면 캡슐이 길수록 어긋난다.
         *          반구의 v 는 위 [0, 0.25] · 아래 [0.75, 1] 이다. 원통부(0.25~0.75)와 이어진다.
         */
        MeshBuildVertex makeCapVertex( const CapsuleShape& shape, uint32 stack, uint32 slice, bool bTop )
        {
            const float32 phi    = MathUtil::kHalfPi * static_cast<float32>( stack ) / static_cast<float32>( shape._stackCount );
            const float32 theta  = sliceAngle( slice, shape._sliceCount );
            const float32 ringY  = shape._radius * MathUtil::sin( phi );
            const float32 ringR  = shape._radius * MathUtil::cos( phi );
            const float32 offset = bTop ? shape._halfY : -shape._halfY;
            const float3  position{ ringR * MathUtil::cos( theta ), offset + ( bTop ? ringY : -ringY ), ringR * MathUtil::sin( theta ) };
            const float3  center{ 0.0f, offset, 0.0f };
            const float3  delta  = position - center;
            const float3  normal = ( delta.getLengthSquared() > MathUtil::kEpsilon ) ? delta.normalized() : float3{ 0.0f, bTop ? 1.0f : -1.0f, 0.0f };
            const float32 ratio  = static_cast<float32>( stack ) / static_cast<float32>( shape._stackCount );
            const float32 v      = bTop ? ( kCapsuleCapVSpan - ratio * kCapsuleCapVSpan ) : ( kCapsuleLowerCapV + ratio * kCapsuleCapVSpan );
            return MeshBuildVertex{ position, normal, revolvedUV( slice, shape._sliceCount, v ) };
        }

        /**
         * @brief 원뿔 옆면 노멀입니다. 기울기를 반영한다. 높이 h, 밑반지름 r 인 원뿔의 옆면 노멀은 normalize( h*cosθ, r, h*sinθ ) 다.
         *        방사 방향(수평)으로 두면 원뿔이 원통처럼 칠해진다.
         */
        float3 coneSideNormal( const float3& basePoint, float32 height, float32 radius )
        {
            return float3{ height * basePoint._x / radius, radius, height * basePoint._z / radius }.normalized();
        }

        /** @brief 사각형 메시(XY 평면)의 꼭짓점입니다. 노멀은 +Z(이 감김의 면 노멀), UV 는 좌하단 (0,0) → 우상단 (1,1) 입니다. */
        MeshVertex makeRectVertex( float32 x, float32 y )
        {
            return MeshVertex::make( float3{ x, y, 0.0f }, float3{ 0.0f, 0.0f, 1.0f }, float2{ x + 0.5f, 0.5f - y }, float4{ 1.0f, 1.0f, 1.0f, 1.0f } );
        }

        /**
         * @brief 스프라이트 사각형의 꼭짓점입니다. 앞면(-Z 를 향함)은 +Z 를 보는 카메라의 화면 오른쪽이 +X 라 u 는 +X 로 는다.
         *        뒷면(+Z 를 향함)은 그 카메라의 화면 오른쪽이 -X 라 u 는 -X 로 는다. v 는 두 면 모두 위가 0 이다.
         */
        MeshVertex makeSpriteVertex( float32 x, float32 y, float32 normalZ )
        {
            const float32 u = ( normalZ < 0.0f ) ? ( x + 0.5f ) : ( 0.5f - x );
            return MeshVertex::make( float3{ x, y, 0.0f }, float3{ 0.0f, 0.0f, normalZ }, float2{ u, 0.5f - y }, float4{ 1.0f, 1.0f, 1.0f, 1.0f } );
        }

        /** @brief 잔디 잎의 정점 하나를 넣습니다. 색은 흰색입니다. */
        void appendGrassVertex( vector<MeshVertex>& outList, const float3& normal, const float3& position, float32 u, float32 v )
        {
            outList.push_back( MeshVertex::make( position, normal, float2{ u, v }, float4{ 1.0f, 1.0f, 1.0f, 1.0f } ) );
        }

        /** @brief 평면 격자의 (ix, iz) 모서리입니다. 면은 로컬 y = 0, 범위는 [-0.5, 0.5] 입니다. */
        float3 makePlaneCorner( uint32 ix, uint32 iz, float32 step )
        {
            return float3{ -0.5f + static_cast<float32>( ix ) * step, 0.0f, -0.5f + static_cast<float32>( iz ) * step };
        }

        /** @brief 내장 도형 표의 정책입니다. 표는 에셋 매니저가 내장 캐시로 만들어 소유한다(Engine.dll 안이라 모듈 핫 리로드에 사라지지 않는다). */
        struct PrimitiveMeshCachePolicy
        {
            using KeyType                                    = hashed_string;
            using ValueType                                  = Mesh;
            static constexpr const utf8*      kAssetTypeName = "PrimitiveMesh";
            static constexpr AssetCacheSource kSource        = AssetCacheSource::Built;
            static constexpr MemoryTag        kMemoryTag     = PrimitiveMeshBuilder::kMemoryTag;
        };

        /**
         * @brief 원점 중심 UV 구입니다(지름 1). @p stackCount 는 위아래 분할 수(2 이상), @p sliceCount 는 둘레 분할 수(3 이상)입니다.
         * @details 큐브 하나만으로는 검증이 부족합니다. 삼각형이 12개뿐이고 면이 축에 정렬돼 있어서 래스터화, 보간, 컬링 어느 것도 제대로 검증하지 못합니다.
         */
        shared_ptr<Mesh> createBuiltinSphere( const uint32 stackCount, const uint32 sliceCount )
        {
            shared_ptr<Mesh>   mesh = Mesh::create( MeshCPUAccess::Keep );
            vector<MeshVertex> listVert;
            listVert.reserve( static_cast<size_t>( stackCount ) * sliceCount * 6 );

            constexpr float32 kRadius = 0.5f;
            for ( uint32 stack = 0; stack < stackCount; ++stack )
            {
                for ( uint32 slice = 0; slice < sliceCount; ++slice )
                {
                    const MeshBuildVertex topLeft     = makeSphereVertex( stack, slice, stackCount, sliceCount, kRadius );
                    const MeshBuildVertex topRight    = makeSphereVertex( stack, slice + 1, stackCount, sliceCount, kRadius );
                    const MeshBuildVertex bottomLeft  = makeSphereVertex( stack + 1, slice, stackCount, sliceCount, kRadius );
                    const MeshBuildVertex bottomRight = makeSphereVertex( stack + 1, slice + 1, stackCount, sliceCount, kRadius );
                    // 구의 노멀은 원점 기준 방향 그대로다. 면 노멀을 쓰면 각져 보인다.
                    // 극에서는 한 쪽이 한 점으로 모여 퇴화 삼각형이 된다. 그건 넣지 않는다.
                    if ( stack != 0 )
                        appendTriangle( listVert, topLeft, bottomLeft, topRight );
                    if ( stack + 1 != stackCount )
                        appendTriangle( listVert, topRight, bottomLeft, bottomRight );
                }
            }

            mesh->setTriangleListWelded( std::move( listVert ) );
            return mesh;
        }

        /** @brief 원점 중심 실린더입니다(지름 1, 높이 1). 옆면과 위아래 뚜껑으로 이루어집니다. */
        shared_ptr<Mesh> createBuiltinCylinder( const uint32 sliceCount )
        {
            shared_ptr<Mesh>   mesh = Mesh::create( MeshCPUAccess::Keep );
            vector<MeshVertex> listVert;
            listVert.reserve( static_cast<size_t>( sliceCount ) * kRevolvedVertexReserve );

            constexpr float32 kRadius = 0.5f;
            constexpr float32 kHalfY  = 0.5f;
            for ( uint32 slice = 0; slice < sliceCount; ++slice )
            {
                // 옆면 UV: u 는 둘레, v 는 높이. 뚜껑은 평면 투영이라 `appendFlatTriangle` 이 알아서 한다.
                const RevolvedQuad quad = makeRevolvedQuad( slice, sliceCount, kRadius, kHalfY );
                appendRevolvedSide( listVert, quad, slice, sliceCount, 0.0f, 1.0f );
                // 뚜껑은 실제로 평평하다. 면 노멀(±Y)이 맞다.
                appendFlatTriangle( listVert, float3{ 0.0f, kHalfY, 0.0f }, quad._upper0, quad._upper1 );
                appendFlatTriangle( listVert, float3{ 0.0f, -kHalfY, 0.0f }, quad._lower1, quad._lower0 );
            }

            mesh->setTriangleListWelded( std::move( listVert ) );
            return mesh;
        }

        /** @brief 원점 중심 캡슐입니다(지름 1, 원통부 높이 1). 반구, 옆면, 반구로 이루어집니다. */
        shared_ptr<Mesh> createBuiltinCapsule( const uint32 stackCount, const uint32 sliceCount )
        {
            shared_ptr<Mesh>   mesh = Mesh::create( MeshCPUAccess::Keep );
            vector<MeshVertex> listVert;
            listVert.reserve( static_cast<size_t>( stackCount ) * sliceCount * kRevolvedVertexReserve );

            constexpr float32 kRadius = 0.5f;
            constexpr float32 kHalfY  = 0.5f;
            // 반구는 중심을 ±kHalfY 로 옮긴 구면이다. 원통부와 이어 붙이면 캡슐이 된다.
            const CapsuleShape shape{ stackCount, sliceCount, kRadius, kHalfY };

            for ( uint32 slice = 0; slice < sliceCount; ++slice )
            {
                // 원통부의 v 는 [0.25, 0.75] 를 쓴다. 위아래 반구가 나머지 절반을 나눠 갖는다.
                appendRevolvedSide( listVert, makeRevolvedQuad( slice, sliceCount, kRadius, kHalfY ), slice, sliceCount, kCapsuleCapVSpan, kCapsuleLowerCapV );

                for ( uint32 stack = 0; stack < stackCount; ++stack )
                {
                    for ( uint32 capIndex = 0; capIndex < 2; ++capIndex )
                    {
                        const bool bTop = ( capIndex == 0 );

                        const MeshBuildVertex nearLeft  = makeCapVertex( shape, stack, slice, bTop );
                        const MeshBuildVertex nearRight = makeCapVertex( shape, stack, slice + 1, bTop );
                        const MeshBuildVertex farLeft   = makeCapVertex( shape, stack + 1, slice, bTop );
                        const MeshBuildVertex farRight  = makeCapVertex( shape, stack + 1, slice + 1, bTop );
                        if ( bTop )
                        {
                            appendTriangle( listVert, nearLeft, farLeft, nearRight );
                            if ( stack + 1 != stackCount )
                                appendTriangle( listVert, nearRight, farLeft, farRight );
                        }
                        else
                        {
                            appendTriangle( listVert, nearLeft, nearRight, farLeft );
                            if ( stack + 1 != stackCount )
                                appendTriangle( listVert, nearRight, farRight, farLeft );
                        }
                    }
                }
            }

            mesh->setTriangleListWelded( std::move( listVert ) );
            return mesh;
        }

        /** @brief 원점 중심 원뿔입니다(밑지름 1, 높이 1). 옆면과 밑면으로 이루어집니다. */
        shared_ptr<Mesh> createBuiltinCone( const uint32 sliceCount )
        {
            shared_ptr<Mesh>   mesh = Mesh::create( MeshCPUAccess::Keep );
            vector<MeshVertex> listVert;
            listVert.reserve( static_cast<size_t>( sliceCount ) * 6 );

            constexpr float32 kRadius = 0.5f;
            constexpr float32 kHalfY  = 0.5f;
            const float3      apex{ 0.0f, kHalfY, 0.0f };
            for ( uint32 slice = 0; slice < sliceCount; ++slice )
            {
                // 밑면 둘레의 두 점은 회전체 조각의 아래 두 꼭짓점이다.
                const RevolvedQuad quad  = makeRevolvedQuad( slice, sliceCount, kRadius, kHalfY );
                const float3&      base0 = quad._lower0;
                const float3&      base1 = quad._lower1;

                // 옆면 노멀은 기울기를 반영한다(`coneSideNormal`).
                constexpr float32 kHeight     = kHalfY * 2.0f;
                const float3      sideNormal0 = coneSideNormal( base0, kHeight, kRadius );
                const float3      sideNormal1 = coneSideNormal( base1, kHeight, kRadius );
                // 꼭짓점의 노멀은 정의되지 않는다. 양옆 노멀의 평균을 쓴다(관례). UV 도 같은 이유로 중간이다.
                const float3  apexNormal = ( sideNormal0 + sideNormal1 ).normalized();
                const float32 apexU      = ( static_cast<float32>( slice ) + 0.5f ) / static_cast<float32>( sliceCount );
                appendTriangle( listVert, MeshBuildVertex{
                                              base0, sideNormal0, revolvedUV( slice, sliceCount, 1.0f )
                },
                                MeshBuildVertex{ apex, apexNormal, float2{ apexU, 0.0f } }, MeshBuildVertex{ base1, sideNormal1, revolvedUV( slice + 1, sliceCount, 1.0f ) } );
                // 밑면은 실제로 평평하다. 면 노멀(-Y)이 맞다.
                appendFlatTriangle( listVert, float3{ 0.0f, -kHalfY, 0.0f }, base1, base0 );
            }

            mesh->setTriangleListWelded( std::move( listVert ) );
            return mesh;
        }

        /** @brief 원점 중심 단위 2D 쿼드입니다(범위 [-0.5,0.5]). XY 평면이라 화면을 마주 봅니다. */
        shared_ptr<Mesh> createBuiltinQuad()
        {
            shared_ptr<Mesh>   mesh     = Mesh::create( MeshCPUAccess::Keep );
            vector<MeshVertex> listVert = {
                makeRectVertex( -0.5f, -0.5f ),
                makeRectVertex( 0.5f, -0.5f ),
                makeRectVertex( 0.5f, 0.5f ),
                makeRectVertex( -0.5f, -0.5f ),
                makeRectVertex( 0.5f, 0.5f ),
                makeRectVertex( -0.5f, 0.5f ),
            };
            mesh->setTriangleListWelded( std::move( listVert ) );
            return mesh;
        }

        /**
         * @brief 스프라이트 사각형입니다(XY 평면, 한 변 1). 양면이고 어느 쪽에서 봐도 텍스처가 바로 읽힙니다.
         * @details 앞면은 -Z 를 향합니다. 카메라의 기본 방향(+Z 를 보고 화면 오른쪽이 +X, 위가 +Y)이 마주 보는 면이고 2D 게임의 화면입니다.
         *          그 면의 u 는 +X 로 늘어납니다. 뒷면(+Z 를 향하며, -Z 를 보는 카메라가 봅니다. 씬의 기본 GameCamera 가 그렇습니다)은 u 가 -X 로 늘어 글자가
         *          뒤집히지 않습니다. v 는 두 면 모두 위가 0 입니다.
         *          주의: 스프라이트에 3D 쿼드(`createBuiltinQuad`, +Z 한 면, u 가 +X)를 쓰지 마십시오. 그 면은 -Z 를 보는 카메라에서만 보이는데
         *          그 카메라의 화면 오른쪽은 -X 라서 모든 스프라이트가 좌우로 뒤집혀 그려지고, 2D 카메라(+Z 를 봄)에서는 후면 컬링으로
         *          아예 사라집니다. 유니티 스프라이트도 양면입니다(Cull Off). 투명 패스는 후면을 걸러 내므로 한 시점에서는 한 면만 그려집니다.
         */
        shared_ptr<Mesh> createBuiltinSprite()
        {
            shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            // 감김은 이 엔진의 앞면 규약((b - a) x (c - a) 가 그 면의 노멀)을 따른다. 앞 · 뒷면의 u 방향은 `makeSpriteVertex` 주석.
            vector<MeshVertex> listVert = {
                makeSpriteVertex( -0.5f, -0.5f, -1.0f ),
                makeSpriteVertex( 0.5f, 0.5f, -1.0f ),
                makeSpriteVertex( 0.5f, -0.5f, -1.0f ),
                makeSpriteVertex( -0.5f, -0.5f, -1.0f ),
                makeSpriteVertex( -0.5f, 0.5f, -1.0f ),
                makeSpriteVertex( 0.5f, 0.5f, -1.0f ),
                makeSpriteVertex( -0.5f, -0.5f, 1.0f ),
                makeSpriteVertex( 0.5f, -0.5f, 1.0f ),
                makeSpriteVertex( 0.5f, 0.5f, 1.0f ),
                makeSpriteVertex( -0.5f, -0.5f, 1.0f ),
                makeSpriteVertex( 0.5f, 0.5f, 1.0f ),
                makeSpriteVertex( -0.5f, 0.5f, 1.0f ),
            };
            mesh->setTriangleListWelded( std::move( listVert ) );
            return mesh;
        }

        /**
         * @brief 풀 한 포기입니다. 뿌리가 원점(y = 0)에 있고 끝으로 갈수록 가는 잎 @p bladeCount 장으로 이루어집니다(반지름 약 0.25, 높이 약 0.5..0.8).
         * @details 잎은 양면(두 감김)입니다. 패스의 후면 컬링 아래에서도 어느 쪽에서나 보입니다. 노멀은 잎 면보다 위쪽으로 기울여(풀밭이 하늘
         *          빛을 받는 흔한 근사) 양면이 같은 빛을 받습니다. 잎 배치는 고정 시드를 쓰므로 늘 같은 풀 포기가 나옵니다.
         */
        shared_ptr<Mesh> createBuiltinGrassClump( const uint32 bladeCount )
        {
            // 고정 씨앗 — 포기 모양이 실행마다 같아야 스크린샷이 비교된다.
            DeterministicRandom32 random{ kGrassSeed };

            constexpr uint32   kSegmentCount = 3;
            vector<MeshVertex> listVertex;
            listVertex.reserve( static_cast<size_t>( bladeCount ) * kSegmentCount * kRevolvedVertexReserve );
            for ( uint32 bladeIndex = 0; bladeIndex < bladeCount; ++bladeIndex )
            {
                const float32 angle  = random.nextFloat() * MathUtil::kTwoPi;
                const float32 radius = random.nextFloat() * kGrassRadius;
                const float32 height = 0.5f + random.nextFloat() * kGrassHeightRange;
                const float32 width  = kGrassWidthBase + random.nextFloat() * kGrassWidthRange;
                const float32 lean   = kGrassLeanBase + random.nextFloat() * kGrassLeanRange;
                const float32 facing = random.nextFloat() * MathUtil::kTwoPi;
                const float3  root{ MathUtil::cos( angle ) * radius, 0.0f, MathUtil::sin( angle ) * radius };
                const float3  across{ MathUtil::cos( facing ), 0.0f, MathUtil::sin( facing ) };
                const float3  outward{ -across._z, 0.0f, across._x };
                const float3  normal = ( outward * kGrassNormalTilt + float3::Up ).normalized();
                // 잎은 위로 갈수록 가늘어지고 outward 쪽으로 휜다(포물선). 마디마다 (왼쪽, 오른쪽) 두 점.
                float3 arrLeft[kSegmentCount + 1];
                float3 arrRight[kSegmentCount + 1];
                for ( uint32 node = 0; node <= kSegmentCount; ++node )
                {
                    const float32 ratio     = static_cast<float32>( node ) / static_cast<float32>( kSegmentCount );
                    const float32 halfWidth = 0.5f * width * ( 1.0f - ratio );
                    const float3  center    = root + float3::Up * ( height * ratio ) + outward * ( lean * ratio * ratio );
                    arrLeft[node]           = center - across * halfWidth;
                    arrRight[node]          = center + across * halfWidth;
                }
                for ( uint32 node = 0; node < kSegmentCount; ++node )
                {
                    const float32 v0 = 1.0f - static_cast<float32>( node ) / static_cast<float32>( kSegmentCount );
                    const float32 v1 = 1.0f - static_cast<float32>( node + 1 ) / static_cast<float32>( kSegmentCount );
                    // 앞면과 뒷면(감김을 뒤집은 같은 삼각형) — 끝 마디는 폭이 0 이라 삼각형 하나가 납작해지지만 그대로 둔다(넓이 0 은 그려지지 않는다).
                    appendGrassVertex( listVertex, normal, arrLeft[node], 0.0f, v0 );
                    appendGrassVertex( listVertex, normal, arrLeft[node + 1], 0.0f, v1 );
                    appendGrassVertex( listVertex, normal, arrRight[node + 1], 1.0f, v1 );
                    appendGrassVertex( listVertex, normal, arrLeft[node], 0.0f, v0 );
                    appendGrassVertex( listVertex, normal, arrRight[node + 1], 1.0f, v1 );
                    appendGrassVertex( listVertex, normal, arrRight[node], 1.0f, v0 );
                    appendGrassVertex( listVertex, normal, arrLeft[node], 0.0f, v0 );
                    appendGrassVertex( listVertex, normal, arrRight[node + 1], 1.0f, v1 );
                    appendGrassVertex( listVertex, normal, arrLeft[node + 1], 0.0f, v1 );
                    appendGrassVertex( listVertex, normal, arrLeft[node], 0.0f, v0 );
                    appendGrassVertex( listVertex, normal, arrRight[node], 1.0f, v0 );
                    appendGrassVertex( listVertex, normal, arrRight[node + 1], 1.0f, v1 );
                }
            }
            shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            mesh->setTriangleListWelded( std::move( listVertex ) );
            return mesh;
        }

        using PrimitiveCreateFunction = shared_ptr<Mesh> ( * )();

        constexpr uint32 kSphereStackCount  = 12; ///< 구의 위아래 분할 수
        constexpr uint32 kCapsuleStackCount = 6;  ///< 캡슐 반구 하나의 위아래 분할 수
        constexpr uint32 kRoundSliceCount   = 16; ///< 회전체(구 · 실린더 · 캡슐 · 원뿔)의 둘레 분할 수
        constexpr uint32 kGrassBladeCount   = 8;  ///< 풀 포기의 잎 수

        /** @brief 내장 도형 하나의 이름과 생성 함수입니다. */
        struct PrimitiveShape
        {
            string_view             _name;
            PrimitiveCreateFunction _create;
        };

        /** @brief 내장 도형 표입니다. 이름과 생성 식은 `SW_BUILTIN_MESH_LIST` 한 벌에서 온다. */
#define SW_BUILTIN_MESH_SHAPE( name, createExpression ) PrimitiveShape{ MeshAssetFormat::kBuiltin##name, []() -> shared_ptr<Mesh> { return createExpression; } },
        constexpr PrimitiveShape kArrPrimitiveShape[] = { SW_BUILTIN_MESH_LIST( SW_BUILTIN_MESH_SHAPE ) };
#undef SW_BUILTIN_MESH_SHAPE

        /**
         * @brief 프리미티브 id 의 도형 표 칸입니다. 모르면 nullptr 입니다.
         * @details 만들기와 공유 캐시가 같은 판정을 써야 합니다. id 는 표의 철자 그대로만 받는다 — 별칭(`Rect` · `Ground`)과 대소문자 무시는
         *          같은 기하를 여러 철자로 적게 해 캐시 자리와 배치를 가르므로 두지 않는다. 빈 id 는 큐브다(기본 메시).
         *          타입 있는 메시 칸이 받는 이름(`MeshAssetFormat::kArrBuiltinName`)도 같은 목록에서 나온다.
         */
        const PrimitiveShape* findShape( const string_view meshID )
        {
            if ( meshID.empty() )
                return &kArrPrimitiveShape[0];
            for ( const PrimitiveShape& shape : kArrPrimitiveShape )
            {
                if ( shape._name == meshID )
                    return &shape;
            }
            return nullptr;
        }
    } // namespace

    shared_ptr<Mesh> PrimitiveMeshBuilder::createBuiltinCube()
    {
        shared_ptr<Mesh>   mesh = Mesh::create( MeshCPUAccess::Keep );
        vector<MeshVertex> listVert;
        listVert.reserve( kCubeVertexCount );

        // 면마다 색을 달리한다. 어느 면을 보고 있는지가 그림에서 바로 읽혀야 검증이 된다.
        // 노멀 · UV 는 `appendFlatTriangle` 이 면에서 만든다.
        struct CubeFace
        {
            float3 _corner0;
            float3 _corner1;
            float3 _corner2;
            float3 _corner3;
            float4 _color;
        };
        constexpr float32 kHalf      = 0.5f;
        const CubeFace    arrFace[6] = {
            // +Z
            { { -kHalf, -kHalf, kHalf },   { kHalf, -kHalf, kHalf },   { kHalf, kHalf, kHalf },  { -kHalf, kHalf, kHalf }, { 0.92f, 0.35f, 0.28f, 1.0f }},
            // -Z
            { { kHalf, -kHalf, -kHalf }, { -kHalf, -kHalf, -kHalf }, { -kHalf, kHalf, -kHalf },  { kHalf, kHalf, -kHalf }, { 0.28f, 0.45f, 0.92f, 1.0f }},
            // +X
            {  { kHalf, -kHalf, kHalf },  { kHalf, -kHalf, -kHalf },  { kHalf, kHalf, -kHalf },   { kHalf, kHalf, kHalf }, { 0.32f, 0.82f, 0.40f, 1.0f }},
            // -X
            {{ -kHalf, -kHalf, -kHalf },  { -kHalf, -kHalf, kHalf },  { -kHalf, kHalf, kHalf }, { -kHalf, kHalf, -kHalf }, { 0.95f, 0.72f, 0.22f, 1.0f }},
            // +Y
            {  { -kHalf, kHalf, kHalf },    { kHalf, kHalf, kHalf },  { kHalf, kHalf, -kHalf }, { -kHalf, kHalf, -kHalf }, { 0.95f, 0.95f, 0.95f, 1.0f }},
            // -Y
            {{ -kHalf, -kHalf, -kHalf },  { kHalf, -kHalf, -kHalf },  { kHalf, -kHalf, kHalf }, { -kHalf, -kHalf, kHalf }, { 0.45f, 0.45f, 0.50f, 1.0f }},
        };

        for ( const CubeFace& face : arrFace )
        {
            const size_t firstVertex = listVert.size();
            appendFlatTriangle( listVert, face._corner0, face._corner1, face._corner2 );
            appendFlatTriangle( listVert, face._corner0, face._corner2, face._corner3 );
            // 면 색은 노멀에서 뽑은 음영 대신 이 색을 쓴다. 큐브는 면별 색이 곧 검증 수단이다.
            for ( size_t slot = firstVertex; slot < listVert.size(); ++slot )
            {
                listVert[slot].setColor( face._color );
            }
        }

        mesh->setTriangleListWelded( std::move( listVert ) );
        return mesh;
    }

    shared_ptr<Mesh> PrimitiveMeshBuilder::createBuiltinPlane( uint32 segmentCount )
    {
        segmentCount = MathUtil::max( segmentCount, 1u );

        shared_ptr<Mesh>   mesh = Mesh::create( MeshCPUAccess::Keep );
        vector<MeshVertex> listVert;
        listVert.reserve( static_cast<size_t>( segmentCount ) * segmentCount * 6 );

        // 면은 로컬 y = 0 이다(`makePlaneCorner`). 노멀은 정점이 들고 다닌다(+Y).
        constexpr float3 kUp{ 0.0f, 1.0f, 0.0f };
        const float32    step = 1.0f / static_cast<float32>( segmentCount );

        for ( uint32 iz = 0; iz < segmentCount; ++iz )
        {
            for ( uint32 ix = 0; ix < segmentCount; ++ix )
            {
                const float3 p00 = makePlaneCorner( ix, iz, step );
                const float3 p10 = makePlaneCorner( ix + 1, iz, step );
                const float3 p11 = makePlaneCorner( ix + 1, iz + 1, step );
                const float3 p01 = makePlaneCorner( ix, iz + 1, step );

                // 체크무늬로 칠한다. 단색이면 그림자 경계는 보여도 면이 어디까지인지가 안 보여서,
                // 그림자가 맞는 자리에 졌는지 판단할 기준이 사라진다.
                const bool    bDark = ( ( ix + iz ) & 1u ) != 0u;
                const float32 tone  = bDark ? kCheckerDarkTone : kCheckerLightTone;
                const float4  color{ tone, tone, tone * kCheckerBlueTint, 1.0f };

                // 위에서 내려다볼 때 앞면이 되도록 감는다(이 엔진의 앞면 규약). 노멀은 모두 +Y 다.
                // UV 는 격자 칸이 아니라 평면 전체에 0..1 로 편다. 칸마다 0..1 을 주면
                // 텍스처가 칸마다 반복돼 "바닥 한 장" 이 아니라 타일이 된다.
                for ( const float3& position : { p00, p01, p11, p00, p11, p10 } )
                {
                    listVert.push_back( MeshVertex::make( position, kUp, float2{ position._x + 0.5f, position._z + 0.5f }, color ) );
                }
            }
        }

        mesh->setTriangleListWelded( std::move( listVert ) );
        return mesh;
    }

    shared_ptr<Mesh> PrimitiveMeshBuilder::createPrimitive( string_view meshID, PrimitiveVertexColor vertexColor )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        const PrimitiveShape* pShape = findShape( meshID );
        if ( pShape == nullptr )
            return {};

        shared_ptr<Mesh> pMesh = pShape->_create();
        if ( pMesh == nullptr )
            return pMesh;
        vector<MeshVertex> listVertex = pMesh->getCPUView().getVertices();
        vector<uint32>     listIndex  = pMesh->getIndices();
        MeshTangentBuilder::refineSeamEdges( listVertex, listIndex ); // 내장 도형도 임포트한 메시처럼 이음매 변을 가른다
        if ( vertexColor == PrimitiveVertexColor::White )
        {
            // 생성기는 검증 색으로 만든다. 게임이 쓰는 도형은 색을 모두 1 로 — 머티리얼 색이 그대로 보이게.
            for ( MeshVertex& vertex : listVertex )
            {
                vertex.setColor( float4{ 1.0f, 1.0f, 1.0f, 1.0f } );
            }
        }
        // 색 · 변 묶음은 탄젠트 묶기 키가 아니다 — 정점 · 인덱스 · 탄젠트 방향은 생성기의 것 그대로다.
        (void)pMesh->setGeometryWithTangents( std::move( listVertex ), std::move( listIndex ) );
        return pMesh;
    }

    shared_ptr<Mesh> PrimitiveMeshBuilder::getOrCreatePrimitive( string_view meshID )
    {
        const PrimitiveShape* pShape = findShape( meshID );
        if ( pShape == nullptr )
            return {};

        // 캐시는 약한 참조다. 소유는 쓰는 쪽(그리는 실행은 `SceneRHISubsystem` 도)에 있고, 마지막 사용자가 놓으면 메시도 같이 사라진다.
        // 그래서 디바이스가 내려갈 때 이 표가 붙들고 있는 GPU 자원이 없다.
        // 엔진 서비스가 없으면(캐시를 쓸 엔진이 없다) 멈춘다.
        AssetCache<PrimitiveMeshCachePolicy>& cache = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<AssetCache<PrimitiveMeshCachePolicy>>();
        return cache.getOrCreate( hashed_string( pShape->_name ), []( const hashed_string& canonicalID )
        {
            shared_ptr<Mesh> mesh = PrimitiveMeshBuilder::createPrimitive( canonicalID.c_str() );
            if ( mesh != nullptr )
                MeshCache::initRHIOnWorker( *mesh ); // 아직 표에 넣기 전이다
            return mesh;
        } );
    }

    void PrimitiveMeshBuilder::collectSharedPrimitives( vector<shared_ptr<Mesh>>& outListMesh )
    {
        outListMesh.reserve( outListMesh.size() + SW_COUNT_OF( kArrPrimitiveShape ) );
        for ( const PrimitiveShape& shape : kArrPrimitiveShape )
        {
            outListMesh.push_back( getOrCreatePrimitive( shape._name ) );
        }
    }

    SW_BUILT_IN_ASSET_CACHE( PrimitiveMeshCache, AssetCache<PrimitiveMeshCachePolicy> );
} // namespace sw
