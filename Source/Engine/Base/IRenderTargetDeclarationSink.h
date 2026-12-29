/**
 * @file IRenderTargetDeclarationSink.h
 * @brief 렌더 타깃 텍스처의 크기 · 색 공간을 텍스처 캐시보다 먼저 받는 쪽의 인터페이스입니다(`IRenderTargetDeclarationSink`).
 * @details 컴포넌트 모델 코어(`CameraComponent`)는 Graphics 폴더를 include 하지 않는다. 그래서 카메라는 엔진 범위에서 이 인터페이스를 찾아
 *          (`engine::EngineScopeUtil::findSubsystem<IRenderTargetDeclarationSink>()`) 크기를 알린다. 구현은 텍스처 캐시(`TextureCache`)가 가진 수신 객체이고, 에셋 매니저가 소유한 그 캐시의
 *          수신 객체(`getRenderTargetDeclarationSink`)를 엔진 범위에 이 타입으로 건다(등록 줄, `EngineSubsystemRegistration.h`). 함수 칸을 두고 위 층이 채우지 않는다(언리얼 `IModularFeatures` 의 구현 등록과 같은 자리).
 *          범위에 없으면(텍스처 캐시를 걸지 않은 테스트 하네스) 알릴 곳이 없다. 프레임마다 부르는 경로가 아니다 — 카메라 등록과 출력 변경 때만 부른다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @enum RenderTargetColorSpace
     * @brief 렌더 타깃이 담는 색 공간입니다. 형식은 UNORM(`kOffscreenColorFormat`)이라 형식만으로는 알 수 없어서 만드는 쪽이 알린다.
     * @details 언리얼 `UTextureRenderTarget2D::bForceLinearGamma` · `TargetGamma`, 유니티 `RenderTexture` 의 sRGB 읽기/쓰기 자리다. 이 엔진은 sRGB 형식을 렌더 타깃으로
     *          만들지 않으므로(RHIFormatInfo `_bSRGB`) 형식으로 나르지 못하고 텍스처에 따로 둔다. 감마 공간 UI(Canvas · ImGui)는 `Texture2D::isSampledLinear` 로 다시 부호화할지 정한다.
     */
    ENUM()
    enum class RenderTargetColorSpace : uint8
    {
        Undeclared = 0, ///< 아직 아무도 알리지 않았다(머티리얼이 카메라보다 먼저 빌렸다). 이 상태로 UI 에 그리면 오류다
        Linear,         ///< 선형 값: 카메라 렌더 텍스처 뷰(`g_DisplayOutput.z` = 1), 레이어 굽기, 쿠키 아틀라스
        DisplaySignal,  ///< 표시 신호(sRGB 로 부호화한 값): 월드 UI Canvas 대상, 에디터 뷰, 장면 캡처(화면 출력과 같이 부호화한다)
    };

    /**
     * @class IRenderTargetDeclarationSink
     * @brief 렌더 타깃 경로와 크기(픽셀)를 텍스처를 만들기 전에 받습니다. 게임 스레드에서 부릅니다.
     */
    class IRenderTargetDeclarationSink
    {
    public:
        SW_SUBSYSTEM_SLOT( IRenderTargetDeclarationSink, Optional, ScopeOnly );
        /** @brief 렌더 텍스처 경로의 접두사입니다 — 파일이 아니라 크기를 알려 만드는 텍스처다. 텍스처 종류의 정의(`Texture2D::kAssetType`)와 캐시(`TextureCache`)가 같은 글을 쓴다. */
        static constexpr const utf8* kPathPrefix = "rendertarget/";
        /** @brief 텍스처 에셋 종류의 이름입니다. 종류 정의(`Texture2DAssetType`)와 캐시(`TextureCache::kAssetTypeName`)가 이 하나를 읽는다 — 캐시 헤더가 종류 헤더(AssetRef.h 사슬)를 끌지 않고도 이름 사본을 두지 않는다. */
        static constexpr const utf8* kTextureAssetName = "Texture";

        virtual ~IRenderTargetDeclarationSink() = default;

        /**
         * @brief 렌더 텍스처 @p relativePath 의 크기와 색 공간을 알립니다. 크기는 이미 만든 것에 걸지 않는다(다음에 새로 만들 때부터).
         * @details 색 공간은 이미 만든 텍스처에도 건다. 먼저 알린 것과 다르면 오류를 남기고 먼저 알린 것을 지킨다(한 텍스처에 두 쪽이 다른 공간으로 쓰는 것은 데이터 오류다).
         */
        virtual void declareRenderTarget( string_view relativePath, uint32 width, uint32 height, RenderTargetColorSpace colorSpace ) = 0;
    };
} // namespace sw
