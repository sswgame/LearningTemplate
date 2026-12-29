/**
 * @file ShaderBindingLayoutCache.h
 * @brief (셰이더 경로 + define + 셰이더 타깃 포맷) → ShaderBindingLayout 캐시입니다.
 * @details
 *  PSO 를 만들 때 이 캐시로 레이아웃을 얻습니다. 안에서 호출자가 넘긴 타깃 포맷의 리플렉션을 얻고
 *  (쿠킹된 매니페스트가 먼저이고, 개발 빌드는 ShaderCacheSubsystem 로 컴파일한 뒤 런타임 리플렉션으로 폴백합니다)
 *  ShaderBindingLayout::make 합니다. 핫 리로드 때는 파일 경로로 무효화합니다.
 */
#pragma once
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Memory/MemoryTag.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayout.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    enum class RHIBackend : uint32;

    struct RHICapabilities;
    struct RHIPipelineStateDesc;

    /**
     * @class ShaderBindingLayoutCache
     * @brief PSO 변형별 ShaderBindingLayout 캐시입니다. 스레드 안전합니다.
     */
    REFLECT( DevReflect )
    class SW_API ShaderBindingLayoutCache
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 레이아웃을 짓는 동안의 할당 태그입니다. */
        static constexpr MemoryTag kMemoryTag = MemoryTag::Shader;
        /** @brief 빈 캐시로 만듭니다. */
        ShaderBindingLayoutCache() = default;

        /** @brief 복사를 금지합니다. */
        ShaderBindingLayoutCache( const ShaderBindingLayoutCache& )            = delete;
        ShaderBindingLayoutCache& operator=( const ShaderBindingLayoutCache& ) = delete;

        /**
         * @brief PSO 디스크립터로 레이아웃을 얻습니다. 캐시에 있으면 바로 반환합니다.
         * @param targetFormat 리플렉션에 쓸 셰이더 타깃 포맷. 호출자가 실제 활성 백엔드를 넘깁니다(`IRHIDevice::getBackendType`).
         *        셰이더 층은 RHI 를 모르므로 백엔드가 아니라 포맷을 받습니다. 전역 상태를 쓰지 않습니다. 한 프로세스에 여러 IRHIDevice 가 공존하는
         *        경로(멀티 백엔드 테스트 등)에서 전역값이 실제 디바이스와 어긋나면 엉뚱한 셰이더
         *        변형을 리플렉션해 바인딩 슬롯이 통째로 빠지는 문제가 생깁니다.
         * @param capabilities 그 장치의 능력. PSO 를 만드는 쪽과 같은 스테이지 변형을 리플렉션하는 데 쓴다(`RHIShaderRequest::resolveGraphics`).
         * @details 그래픽스 PSO 는 VS+PS(있으면 GS 등), 컴퓨트 PSO 는 CS 를 리플렉션합니다.
         *          컴파일이나 리플렉션에 실패하면 빈 레이아웃을 캐시하고 반환합니다.
         * @return 캐시가 소유하는 레이아웃 참조입니다(캐시 수명 동안 유효합니다).
         */
        const ShaderBindingLayout& getOrCreate( const RHIPipelineStateDesc& desc, RHIBackend targetFormat, const RHICapabilities& capabilities );

        /**
         * @brief 주어진 셰이더 파일 경로에 의존하는 캐시 항목을 표에서 뺍니다(핫 리로드). 일치 규칙은 `matchesShaderPath` 입니다.
         * @details 뺀 항목은 캐시가 사라질 때까지 들고 있다. 병렬 기록 스레드가 쥔 참조(`RenderPSOCache` 의 PSO별 레이아웃)가 무효화 뒤에도 읽힌다.
         */
        void invalidateByShaderPath( string_view shaderRelativePath );

        /**
         * @brief 무효화의 경로 일치 규칙입니다 — 한쪽이 다른 쪽을 품으면 같은 셰이더입니다. 둘 중 하나가 비면 거짓입니다.
         * @details 재컴파일기가 알리는 소스 ID 와 PSO desc 의 경로는 도메인 접두가 다를 수 있다. 레이아웃을 버리는 쪽과 그 레이아웃을 쥔 PSO 를 놓는 쪽(`RenderPSOCache`)이
         *          같은 규칙을 써야 놓지 않은 PSO 가 지운 레이아웃을 가리키지 않는다.
         */
        [[nodiscard]] static bool matchesShaderPath( string_view sourcePath, string_view shaderPath );
        /** @brief 서술 @p desc 의 정점 · 픽셀 · 컴퓨트 경로 가운데 하나라도 @p shaderPath 와 같은 셰이더면 true 입니다(`matchesShaderPath`). PSO 를 빼는 쪽과 미리 다시 짓는 쪽이 같은 답을 본다. */
        [[nodiscard]] static bool usesShader( const RHIPipelineStateDesc& desc, string_view shaderPath );

        /** @brief 표를 비웁니다. 내준 참조는 `invalidateByShaderPath` 처럼 캐시 수명 동안 남습니다. */
        void clear();

    private:
        /** @brief 캐시 키입니다(셰이더 경로 · 진입점 · 형식 · 정렬한 define 을 경로 · 식별자에 올 수 없는 줄바꿈으로 잇는다). 상태를 읽지 않는다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static hashed_string makeCacheKey( const RHIPipelineStateDesc& desc, RHIBackend targetFormat );

    private:
        struct CacheEntry
        {
            ShaderBindingLayout _layout;
            vector<string>      _listSourcePath; ///< 무효화 매칭용(VS/PS/CS 경로)
        };

    private:
        // unique_ptr 로 저장해 unordered_map 리해시가 일어나도 반환한 참조와 포인터가 안정적이게 한다
        // (병렬 커맨드 기록에서 layoutForPSO 포인터가 재배치로 무효화되면 데이터 레이스).
        mutable mutex                                                  _mutex;
        unordered_map<hashed_string, unique_ptr<CacheEntry>> _mapEntry SW_GUARDED_BY( _mutex );
        /// 표에서 뺀 항목이다. 핫 리로드 한 번에 그 셰이더의 변형 수만큼 쌓인다. 언리얼은 셰이더 맵을 참조 수로 살리는데, 여기서는 캐시 수명 끝까지 들고 있는 것으로 줄였다.
        vector<unique_ptr<CacheEntry>> _listRetired SW_GUARDED_BY( _mutex );
        /// 무효화(`invalidateByShaderPath` · `clear`)마다 올린다. 리플렉션을 시작할 때와 넣을 때 값이 다르면 그 레이아웃은 표에 넣지 않는다.
        uint64 _invalidateSerial SW_GUARDED_BY( _mutex ){ 0 };
    };
} // namespace sw
