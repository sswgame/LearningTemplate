/**
 * @file CookSourceRules.h
 * @brief 쿠커가 구울 저작 소스를 고르는 규칙입니다. 쿠커 · 에디터만 쓰므로 DevTools 에 있다. 저작 이름과 쿠킹본 이름의 짝은 런타임도 읽는 `AssetCookPath` 다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

namespace sw
{
    struct AssetTypeDesc;

    /**
     * @class CookSourceFile
     * @brief 쿠커가 구울 저작 소스 하나(에셋 id와 디스크 경로)입니다. `CookSourceRules::collectFilesToCook` 만 만든다.
     * @details 생성자를 막아 두어 쿠커가 콘텐츠 훑기 루프를 따로 쓰고 상대 경로를 직접 자를 수 없다. 그러면 빼는 규칙(비활성 게임 팩 등)이 한 쿠커에서 빠진다.
     */
    class CookSourceFile
    {
    public:
        /** @brief 콘텐츠 루트 기준 에셋 id(구분자 `/`)입니다. */
        [[nodiscard]] const string& getAssetID() const { return _assetID; }
        /** @brief 읽을 파일의 디스크 경로입니다. 대상 플랫폼(`AssetPaths::getTargetPlatform`)의 전용 파일이 있으면 기본 파일 대신 그것이다. */
        [[nodiscard]] const AbsolutePath& getPath() const { return _path; }

    private:
        friend struct CookSourceRules;
        CookSourceFile( string assetID, AbsolutePath path )
            : _assetID{ std::move( assetID ) }
            , _path{ std::move( path ) }
        {
        }

    private:
        string       _assetID;
        AbsolutePath _path;
    };

    /** @struct CookSourceRules @brief 쿠킹 입력 · 출력 이름의 판정과 소스 훑기입니다. 접미사와 역할은 종류 표(`AssetTypeRegistry`)에서 나온다. */
    struct SW_DEV_TOOLS_API CookSourceRules
    {
        /** @brief 쿠커가 쿠킹하는 저작 소스(`.scene.xml` · `.prefab.xml`)이면 true 입니다. */
        static bool isCookableSource( string_view path );
        /** @brief 쿠커가 만드는 쿠킹본 이름(`.scene.bin` · `.prefab.bin`)이면 true 입니다. 소스 트리에서 보이면 낡은 잔재입니다(팩 쿠커가 넣지 않는다). */
        static bool isCookedOutput( string_view path );
        /** @brief @p type 의 저작 소스 접미사를 정의 순서대로 @p outListSuffix 에 더합니다(정적 문자열이라 들고 있어도 됩니다). */
        static void appendSourceSuffixes( const AssetTypeDesc& type, vector<string_view>& outListSuffix );
        /**
         * @brief @p contentRoot 아래에서 쿠커가 구울 저작 소스를 경로순으로 @p outListSource 에 담습니다. 이름이 @p listSuffix 가운데 하나로 끝나는 파일만 담는다.
         * @details 쿠커(씬 · 내비 · VAT · 프리팹 · 로컬라이제이션 · 머티리얼 그래프)는 소스를 이것으로만 훑고, 빼는 규칙(작업 도메인, `collectContentFiles`)은 모두 여기 있다.
         * @return 폴더를 훑지 못했거나, 훑은 파일이 콘텐츠 루트 아래 에셋 id 가 아니면(링크로 루트 밖에 닿았다) 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool collectFilesToCook( const AbsolutePath& contentRoot, const vector<string_view>& listSuffix, vector<CookSourceFile>& outListSource );
    };
} // namespace sw
