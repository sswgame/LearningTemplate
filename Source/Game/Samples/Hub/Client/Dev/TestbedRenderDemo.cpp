#include "pch.h"

#include "Game/Samples/Hub/Client/Dev/TestbedRenderDemo.h"

#include "Core/Container/vector.h"
#include "Core/Math/Color.h"
#include "Core/Math/MatrixMath.h"

#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"

#include "Game/Samples/Hub/Client/Dev/StressTestSceneSettings.h"

// 렌더러 헤더를 쓰는 시연이라 클라이언트 전용 소스(`Client/`)다 — 전용 서버는 짓지 않는다.

namespace sw
{
    namespace
    {
        /** @brief 큐브 요소를 내는 렌더 스레드 프록시입니다. 값은 `setElements`(프레임 시작에 렌더 스레드가 적용하는 갱신)로만 바뀝니다. */
        class TestbedDrawDemoProxy final : public IExtensionSceneProxy
        {
        public:
            void setElements( const vector<ExtensionDrawElement>& listElement ) { _listElement = listElement; }
            void collectDrawElements( ExtensionDrawCollector& outValue, const IExtensionSceneProxy::FrameContext& frame ) const override;

        private:
            vector<ExtensionDrawElement> _listElement;
        };

        constexpr float4 kTintColor{ 1.0f, 0.25f, 0.25f, 0.15f }; ///< 붉은 막과 그 블렌드 비율(알파)
        constexpr float4 kRedCubeColor{ 0.9f, 0.3f, 0.2f, 1.0f }; ///< 시연 큐브 셋의 색
        constexpr float4 kGreenCubeColor{ 0.2f, 0.8f, 0.3f, 1.0f };
        constexpr float4 kBlueCubeColor{ 0.2f, 0.4f, 0.9f, 1.0f };

        /// @brief 틴트 셰이더는 PassCB 칸 `g_OutlineColor` 를 틴트 색으로 빌린다(셰이더 머리 주석).
        constexpr const utf8* kColorConstant = "g_OutlineColor";

        ExtensionDrawElement makeCube( float32 x, float32 y, float32 z, const float4& color, uint32 instanceCount )
        {
            ExtensionDrawElement element;
            element._mesh           = hashed_string( MeshAssetFormat::kBuiltinCube ); // 엔진 내장 큐브(`PrimitiveMeshBuilder::getOrCreatePrimitive`)
            element._world          = float4x4::makeTranslation( x, y, z );
            element._instanceCount  = instanceCount;
            element._arrConstant[0] = Color::decodeSRGB( color ); // extension_draw_demo.hlsl 이 요소 상수 0 번을 색으로 읽는다
            return element;
        }
    } // namespace

    void TestbedDrawDemoProxy::collectDrawElements( ExtensionDrawCollector& outValue, [[maybe_unused]] const IExtensionSceneProxy::FrameContext& frame ) const
    {
        for ( const ExtensionDrawElement& element : _listElement )
        {
            (void)outValue.add( element );
        }
    }

    void TestbedRenderDemo::Extension::declarePasses( ExtensionPassBuilder& builder )
    {
        // 큐브 — 장면 색 · 깊이 위에 깊이 테스트로 그린다. 후처리(피사계 심도) 앞이라 뒤 효과가 큐브에도 걸린다.
        ExtensionPassParams drawParams;
        drawParams._name                 = "Testbed.DrawDemo";
        drawParams._injectionPoint       = ExtensionInjectionPoint::PrePostProcess;
        drawParams._listWrite            = { "SceneColor" };
        drawParams._depthAttachment      = "SceneDepth";
        drawParams._program._shaderPath  = _drawShader;
        drawParams._program._bCullBack   = true;
        drawParams._program._bDepthWrite = true;
        builder.addPass( std::move( drawParams ), ExtensionPassExecuteFunction( []( ExtensionPassContext& context )
        { (void)context.drawProxyElements( {} ); } ) );

        // 틴트 — 큐브까지 그려진 장면 색 위에 붉은 막을 비율 0.15 로 블렌드한다. 상수는 값이고, 그리는 일은 렌더러가 한다.
        ExtensionPassParams tintParams;
        tintParams._name                = "Testbed.TintDemo";
        tintParams._injectionPoint      = ExtensionInjectionPoint::PrePostProcess;
        tintParams._listWrite           = { "SceneColor" };
        tintParams._program._shaderPath = _tintShader;
        tintParams._program._bBlend     = true;
        builder.addPass( std::move( tintParams ), ExtensionPassExecuteFunction(
                                                      []( ExtensionPassContext& context )
        {
            const ExtensionConstant arrConstant[] = {
                ExtensionConstant::fromSRGB( hashed_string( kColorConstant ), kTintColor ) };
            (void)context.drawFullscreen( vector_reference<const ExtensionConstant>( arrConstant ) );
        } ) );
    }

    TestbedRenderDemo::Extension::Extension( string_view tintShader, string_view drawShader )
        : _tintShader{ tintShader }
        , _drawShader{ drawShader }
    {
    }

    TestbedRenderDemo::TestbedRenderDemo( RenderExtensionRegistrySubsystem& registry, const StressTestSceneSettings& settings )
        : _extension{ settings._extensionTintShader.get(), settings._extensionDrawShader.get() }
        , _extensionRegistration{ registry.subscribeExtension( &_extension ) }
        , _proxyRegistration{ registry, make_unique<TestbedDrawDemoProxy>() }
    {
        // 게임 스레드가 값을 만들어 프록시 갱신으로 올린다. 렌더 스레드가 다음 프레임 시작에 적용한다(프록시를 읽는 동안 게임 스레드가 쓰는 일이 없다).
        vector<ExtensionDrawElement> listCube;
        listCube.push_back( makeCube( -2.0f, 0.5f, 0.0f, kRedCubeColor, 1 ) );
        listCube.push_back( makeCube( 0.0f, 0.5f, 0.0f, kGreenCubeColor, 1 ) );
        listCube.push_back( makeCube( 2.0f, 0.5f, 2.0f, kBlueCubeColor, 3 ) ); // 인스턴스 셋 — 셰이더가 X 로 펼친다
        // 목록을 값으로 캡처하면 인라인 버퍼(40 B)를 넘어 공유 사본으로 넘긴다.
        (void)_proxyRegistration.update(
            ExtensionProxyUpdateFunction( [pListCube = make_shared<const vector<ExtensionDrawElement>>( std::move( listCube ) )]( IExtensionSceneProxy& proxy )
        { static_cast<TestbedDrawDemoProxy&>( proxy ).setElements( *pListCube ); } ) );
    }
} // namespace sw
