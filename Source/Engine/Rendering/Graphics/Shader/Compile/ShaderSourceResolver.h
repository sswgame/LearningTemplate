/**
 * @file ShaderSourceResolver.h
 * @brief 셰이더 소스의 신원(`ShaderSourceID` — 에셋 경로), 그 소스의 쿠킹된 바이너리 자리(`ShaderBinaryLocation`), 소스와 include 를 디스크로 푸는 해석기(`ShaderSourceResolver` · `ShaderIncludeResolver`)입니다.
 * @details 예전에는 컴파일 요청의 경로 칸에 런타임은 에셋 id, 쿠커는 절대 경로를 넣고, "소스 → `shaders/bin/<rhi>`" 규칙을 세 곳(셰이더 캐시 · 리플렉션 매니페스트 · 쿠커)이
 *          글자 `shaders/` 를 찾아 따로 셈했다(`myshaders/` 같은 폴더에서 셋이 다른 답을 냈다). 이제 소스는 늘 에셋 경로이고, 바이너리 자리는 순수 함수 하나가 정한다.
 *          상용 엔진: 언리얼 가상 셰이더 경로(`/Engine/Private/…`)와 `AddShaderSourceDirectoryMapping`.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/CookJob.h"

namespace sw
{
    class AssetPaths;
    enum class RHIBackend : uint32;

    /**
     * @class ShaderSourceID
     * @brief 셰이더 소스 하나의 에셋 경로입니다(`<도메인>/…/shaders/<상대>.hlsl` — `engine/shaders/forward_lit.hlsl`). 빈 값은 "소스 없음" 입니다.
     * @details 디스크 경로가 아니다 — 문자열에서 암시적으로 만들 수 없어(`AssetID` 와 같다) 쿠커가 절대 경로를 넣던 자리가 컴파일을 지나지 못한다.
     *          경로 첫 칸(도메인) 뒤에 `shaders` 라는 폴더 칸이 있어야 한다(`getShadersFolder`). 그 폴더가 include 검색 · 바이너리 자리의 기준이다.
     */
    class SW_API ShaderSourceID
    {
    public:
        ShaderSourceID() = default;
        /** @brief 에셋 경로 글 @p assetID 를 셰이더 소스로 씁니다. 형식 검사는 쓰는 자리(`getShadersFolder` · 해석기)가 한다. */
        explicit ShaderSourceID( string_view assetID )
            : _id{ assetID }
        {
        }

        /** @brief 비었으면 true 입니다. */
        [[nodiscard]] bool isEmpty() const { return _id.isEmpty(); }
        /** @brief 에셋 id 입니다. */
        [[nodiscard]] const AssetID& id() const { return _id; }
        /** @brief 에셋 경로 글입니다. */
        [[nodiscard]] const string& str() const { return _id.str(); }
        /** @brief 에셋 경로 글(끝에 0)입니다. */
        [[nodiscard]] const utf8* c_str() const { return _id.c_str(); }

        /**
         * @brief 소스가 든 `shaders` 폴더의 에셋 경로입니다(`engine/shaders/sub/x.hlsl` → `engine/shaders`). 첫 `shaders` 폴더 칸까지이고 대소문자는 가리지 않습니다.
         * @return `shaders` 칸이 없거나 맨 앞(도메인 없음)이거나 그 뒤에 파일이 없으면 빈 값입니다 — 부르는 쪽이 오류로 멈춘다.
         */
        [[nodiscard]] optional<string_view> getShadersFolder() const;
        /** @brief `shaders` 폴더 칸 앞의 도메인입니다(`game/hub/Shaders/x.hlsl` → `game/hub`). 빈 값 규칙은 `getShadersFolder` 와 같습니다. */
        [[nodiscard]] optional<string_view> getDomain() const;
        /** @brief 파일 이름의 스템을 소문자로 반환합니다(쿠킹된 바이너리 이름의 앞부분, `ShaderCooker::computeBinaryFileName` 의 입력). */
        [[nodiscard]] string getStemLower() const;

        [[nodiscard]] bool operator==( const ShaderSourceID& other ) const { return _id == other._id; }
        [[nodiscard]] bool operator!=( const ShaderSourceID& other ) const { return _id != other._id; }

    private:
        AssetID _id;
    };

    /**
     * @struct ShaderBinaryLocation
     * @brief 셰이더 소스 하나의 쿠킹된 바이너리 폴더입니다(`<shaders 폴더>/bin/<rhi>` — 에셋 경로). 쿠커는 쿠킹 스테이징의 같은 상대 자리에 쓰고, 런타임은 팩에서 이 id 로 읽습니다.
     * @details 규칙 하나다 — 셰이더 캐시(쿠킹본 읽기) · 리플렉션 매니페스트 · 쿠커 출력이 모두 이 함수로 자리를 정한다(예전에는 세 벌이 글자 `shaders/` 를 따로 찾았다).
     */
    struct SW_API ShaderBinaryLocation
    {
        string _binFolder; ///< `engine/shaders/bin/dx12` 같은 에셋 경로(끝에 `/` 없음)

        /** @brief @p source 의 @p format 바이너리 폴더입니다. 입력만으로 정해진다. @p source 에 `shaders` 폴더 칸이 없으면 빈 값입니다. */
        [[nodiscard]] static optional<ShaderBinaryLocation> make( const ShaderSourceID& source, RHIBackend format );
        /** @brief 도메인 @p domain 의 `shaders` 폴더(`<domain>/shaders` — `ShaderSourceResolver::findDomainShadersFolder` 와 같은 자리) @p format 바이너리 폴더입니다. 쿠킹 판정이 도메인마다 부른다. */
        [[nodiscard]] static ShaderBinaryLocation makeForDomain( string_view domain, RHIBackend format );
        /** @brief 폴더 안 파일 @p fileName 의 에셋 id 입니다. */
        [[nodiscard]] AssetID makeFileID( string_view fileName ) const;
        /**
         * @brief `makeUnderShadersFolder` 의 짝입니다. @p path 가 바이너리 폴더(`…/shaders/bin/<rhi>/` 아래 파일)에 있으면 그 형식, 아니면 빈 값입니다.
         * @details 도메인을 뗀 팩 안 경로(`shaders/bin/dx12/a.dxil`)도 받는다. 칸 단위로 첫 `shaders` 칸만 보고(`ShaderSourceID::getShadersFolder` 와 같다), 형식 폴더는 쿠킹 표(`ShaderCooker::getFormatForSubfolder`)로 푼다.
         */
        [[nodiscard]] static optional<RHIBackend> findBinaryFormat( string_view path );

    private:
        /** @brief `shaders` 폴더 아래 바이너리 폴더 이름입니다. */
        static constexpr const utf8* kBinFolder = "bin";
        /** @brief `<shadersFolder>/bin/<rhi>` — 바이너리 자리 규칙이 사는 한 곳입니다. */
        [[nodiscard]] static ShaderBinaryLocation makeUnderShadersFolder( string_view shadersFolder, RHIBackend format );
    };
} // namespace sw

namespace sw
{
    /**
     * @struct ShaderCompileInput
     * @brief 해석이 끝난 컴파일 입력입니다 — 주 소스, 그 소스가 든 `shaders` 폴더, include 검색 순서(모두 절대 경로).
     * @details 컴파일러(DXC · FXC) · 쿠킹 계획 · 셰이더 캐시 지문이 이 값 하나를 쓴다. 예전에는 셋이 경로 글을 받아 저마다 "절대 경로면 그 파일, 아니면 에셋 id" 로 다시 풀었다.
     */
    struct ShaderCompileInput
    {
        DiskPath         _source;          ///< 주 소스 파일(`.hlsl`)
        DiskPath         _shadersFolder;   ///< 소스가 든 도메인의 `shaders` 폴더 — 가림 검사의 기준
        vector<DiskPath> _listIncludeRoot; ///< `#include` 검색 순서: 소스 폴더 → include 루트 도메인(engine · common)의 `shaders`
    };

    /**
     * @struct ShaderIncludeRootDomain
     * @brief include 루트 도메인 하나입니다(`engine` → `Content/engine/shaders`). 디스크 자리는 에셋 경로 해석(`AssetPaths::toDiskPath`)이 정한다 — 붙인 디스크 도메인도 같은 규칙이다.
     */
    struct ShaderIncludeRootDomain
    {
        string   _domain;        ///< 도메인 이름(문제 글의 이름)
        DiskPath _shadersFolder; ///< 그 도메인의 `shaders` 폴더
    };

    /**
     * @class ShaderIncludeCache
     * @brief include 후보 파일의 바이트와 작업 입력 값의 표입니다. 컴파일 묶음 하나가 함께 씁니다(`ShaderCompileSession` — 그동안 파일이 바뀌지 않는다). 여러 워커가 동시에 부른다.
     */
    class SW_API ShaderIncludeCache
    {
    public:
        /** @brief 후보 파일 하나입니다. */
        struct File
        {
            vector<uint8>       _bytes;
            optional<CookInput> _input;                 ///< 작업에 적을 입력(없는 후보면 해시 없음). 만들지 못했으면 빈 값이고 그 파일은 못 읽은 것이다
            uint8               _bReadable{ SW_FALSE }; ///< 정규 파일이고 바이트를 읽었다
        };

        ShaderIncludeCache();
        ShaderIncludeCache( const ShaderIncludeCache& )            = delete;
        ShaderIncludeCache& operator=( const ShaderIncludeCache& ) = delete;

        /** @brief 후보 @p candidate 를 처음이면 디스크에서 읽고, 다음부터는 표에서 줍니다. 없는 파일도 기억합니다. */
        [[nodiscard]] shared_ptr<const File> read( const DiskPath& candidate );
        /** @brief 후보 하나를 디스크에서 읽어 작업 입력 값과 함께 줍니다(표 없이). 입력 값을 지으므로 쿠킹 작업 안에서만 부른다. */
        [[nodiscard]] static File readFromDisk( const DiskPath& candidate );

    private:
        mutex                                         _mutex;
        unordered_map<string, shared_ptr<const File>> _mapFile;
    };

    /**
     * @class ShaderIncludeResolver
     * @brief `#include` 를 푸는 규칙 하나입니다. DXC include 처리기 · FXC include 처리기 · 가림 검사가 같은 루트 목록을 함께 씁니다.
     * @details 예전에는 include 루트를 셋이 따로 풀었다 — 컴파일러는 에셋 경로로, 쿠킹 판정 · 가림 검사는 "콘텐츠 루트/<도메인>/shaders" 로 이어 붙여 붙인 디스크 도메인의 헤더가 판정에 안 보였다.
     *          값 형식이라 병렬 컴파일 · 쿠킹에서 함께 읽어도 된다(읽기 전용).
     */
    class SW_API ShaderIncludeResolver
    {
    public:
        /** @param pCache 파일을 한 번만 읽는 표(컴파일 묶음). nullptr 이면 부를 때마다 디스크를 본다(실행 중 컴파일) */
        explicit ShaderIncludeResolver( vector<ShaderIncludeRootDomain> listRootDomain, shared_ptr<ShaderIncludeCache> pCache = nullptr );

        /** @brief include 루트 도메인입니다(검색 순서 — engine, common). */
        [[nodiscard]] const vector<ShaderIncludeRootDomain>& getRootDomains() const { return _listRootDomain; }
        /**
         * @brief 이름 그대로 적힌 include @p includeName 을 @p input 의 검색 순서로 찾아 읽습니다(FXC — 이름만 준다). 못 찾으면 빈 값입니다.
         * @details 읽은 파일과 찾아봤지만 없던 앞자리 후보를 이 스레드의 작업(`CookJob`)에 입력으로 적는다 — 그 자리에 헤더가 생기면 가려지므로 "없음" 도 의존이다.
         */
        [[nodiscard]] optional<DiskPath> findInclude( const ShaderCompileInput& input, string_view includeName, vector<uint8>& outBytes ) const;
        /**
         * @brief 컴파일러가 고른 후보 경로 @p candidatePath 를 읽습니다(DXC — 검색 폴더마다 후보를 묻는다). 엄격한 절대 경로인 정규 파일만 받습니다. 없는 후보는 로그 없이 빈 값입니다(다음 폴더로 넘어간다).
         */
        [[nodiscard]] optional<DiskPath> readInclude( const DiskPath& candidate, vector<uint8>& outBytes ) const;
        /**
         * @brief 소스 도메인의 `shaders` 폴더 @p shadersFolder 의 헤더가 include 루트(engine · common)의 헤더와 같은 상대 경로를 가지면 그 쌍을 @p outListProblem 에 적습니다.
         * @details include 검색은 자기 폴더가 먼저라 같은 이름의 헤더가 엔진 헤더를 조용히 가린다. 가림은 고르지 않고 오류로 멈춘다. 컴파일과 쿠킹본 판정이 부른다.
         * @return 문제가 없으면 true 입니다. 헤더 목록을 다 얻지 못했을 때도 false 입니다.
         */
        [[nodiscard]] bool findShadowedHeaders( const DiskPath& shadersFolder, vector<string>& outListProblem ) const;

    private:
        vector<ShaderIncludeRootDomain> _listRootDomain;
        shared_ptr<ShaderIncludeCache>  _pCache;
    };

    /**
     * @class ShaderSourceResolver
     * @brief `ShaderSourceID` 를 컴파일 입력(`ShaderCompileInput`)으로 푸는 해석기 하나입니다. include 규칙(`ShaderIncludeResolver`)을 품는다.
     * @details 에셋 경로 해석(`AssetPaths`)만 쓴다 — 작업 폴더 · 절대 경로 추측이 없다. 컴파일 · 쿠킹 계획 · 셰이더 캐시 · `--verify-shaders` 가 같은 해석기를 만든다.
     */
    class SW_API ShaderSourceResolver
    {
    public:
        /** @brief @p assetPaths 의 우선순위 설정에서 include 루트 도메인(engine · common)의 `shaders` 폴더를 풉니다. 설정에 없거나 폴더가 없으면 오류를 남기고 빈 값입니다. @p pCache 는 include 파일 표(컴파일 묶음)입니다. */
        [[nodiscard]] static optional<ShaderSourceResolver> make( const AssetPaths& assetPaths, shared_ptr<ShaderIncludeCache> pCache = nullptr );

        /** @brief include 규칙입니다. */
        [[nodiscard]] const ShaderIncludeResolver& getIncludeResolver() const { return _includeResolver; }
        /** @brief @p source 를 풉니다. `shaders` 칸이 없거나 파일이 없거나 소스가 자기 `shaders` 폴더 밖으로 풀리면 @p outError 에 까닭을 담고 빈 값입니다. */
        [[nodiscard]] expected<ShaderCompileInput> resolve( const ShaderSourceID& source ) const;
        /** @brief 도메인 @p domain 의 `shaders` 폴더입니다(있는 폴더만). */
        [[nodiscard]] optional<DiskPath> findDomainShadersFolder( string_view domain ) const;

    private:
        ShaderSourceResolver( const AssetPaths& assetPaths, ShaderIncludeResolver includeResolver );

    private:
        const AssetPaths*     _pAssetPaths;
        ShaderIncludeResolver _includeResolver;
    };
} // namespace sw
