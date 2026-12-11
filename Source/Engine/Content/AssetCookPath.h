/**
 * @file AssetCookPath.h
 * @brief 저작 소스 · 쿠킹본 경로 규칙입니다. 에셋 종류 표(`AssetTypeRegistry`)에서 파생합니다.
 * @details XML 에셋 스키마 판(`formatVersion`)의 검사 · 판 올림은 직렬화 층의 `AssetXMLFormat`(`Engine/Serialization/Format/AssetXMLFormat.h`)이다.
 *          저작 기본 포맷은 XML 입니다. JSON 은 도구 · 설정을 주고받는 데 쓰고, JSON 접미사는 쿠킹 입력으로만 에셋 종류가 된다(`AssetTypeRegistry::isSuffixFormatAllowed`).
 *          Shipping 런타임은 쿠킹된 바이너리(PFB2 등)를 로드합니다.
 */
#pragma once
#include "Core/Hash/Hash.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Content/AssetTypeRegistry.h"

namespace sw
{
    /**
     * @class CookSourceFile
     * @brief 쿠커가 구울 저작 소스 하나(에셋 id와 디스크 경로)입니다. `AssetCookPath::collectFilesToCook` 만 만든다.
     * @details 생성자를 막아 두어 쿠커가 콘텐츠 훑기 루프를 따로 쓰고 상대 경로를 직접 자를 수 없다. 그러면 빼는 규칙(비활성 게임 팩 등)이 한 곳에만 남는다.
     */
    class SW_API CookSourceFile
    {
    public:
        /** @brief 콘텐츠 루트 기준 에셋 id(구분자 `/`)입니다. */
        [[nodiscard]] const string& getAssetID() const { return _assetID; }
        /** @brief 디스크 경로입니다. */
        [[nodiscard]] const AbsolutePath& getPath() const { return _path; }

    private:
        friend struct AssetCookPath;
        CookSourceFile( string assetID, AbsolutePath path )
            : _assetID{ std::move( assetID ) }
            , _path{ std::move( path ) }
        {
        }

    private:
        string       _assetID;
        AbsolutePath _path;
    };

    /**
     * @brief 저작 소스 경로와 쿠킹본 경로 사이의 이름 규칙입니다. 로더(씬 · 프리팹)와 쿠커가 모두 여기를 지납니다.
     * @details 규칙은 종류 표(`AssetTypeRegistry`)의 접미사와 역할에서 나온다 — 씬 로더 · 씬 쿠커 · 프리팹 로더 · 프리팹 쿠커 · 팩 쿠커 · 에디터가 각자 확장자를
     *          적으면 쿠킹하는 이름과 읽는 이름이 어긋난다. 접미사는 가장 긴 것이 먼저 맞는다(`.scene.xml` 이 `.scene` 보다 먼저).
     */
    struct SW_API AssetCookPath
    {
        /**
         * @brief 경로의 쿠킹본 경로입니다. 쿠킹하는 것이 아니면 빈 글입니다.
         * @details `.scene.xml` → `.scene.bin`, `.prefab.xml` · `.prefab.json` → `.prefab.bin`. 이미 쿠킹본이면 그대로, 확장자 없는
         *          `.scene` · `.prefab` 은 `.bin` 을 붙입니다. 대소문자는 가리지 않습니다.
         */
        static string toCookedPath( string_view path );
        /** @brief 쿠커가 쿠킹하는 저작 소스(`.scene.xml` · `.prefab.xml` · `.prefab.json`)이면 true 입니다. */
        static bool isCookableSource( string_view path );
        /** @brief 쿠커가 만드는 쿠킹본 이름(`.scene.bin` · `.prefab.bin`)이면 true 입니다. 소스 트리에서 보이면 낡은 잔재입니다(팩 쿠커가 넣지 않는다). */
        static bool isCookedOutput( string_view path );
        /**
         * @brief @p path 가 @p type(씬 · 프리팹 등)의 저작 소스이면 true 입니다. 쿠킹하지 않는 종류는 늘 false 입니다.
         * @details 에디터가 "이것은 씬 · 프리팹인가" 를 이것으로 묻는다(`EditorAssetTypeRegistry`). 에디터가 접미사 표를 따로 들면
         *          쿠커가 쿠킹하지 않는 이름(`_scene.xml` · 확장자 없는 `.scene` · 쿠킹본 `.prefab.bin` 등)도 씬 · 프리팹으로 열고 저장해,
         *          에디터에서는 되는데 배포본에는 없게 된다.
         */
        static bool isCookableSource( string_view path, const AssetTypeDef& type );
        /** @brief @p type 의 저작 소스 접미사를 정의 순서대로 @p outListSuffix 에 더합니다(정적 문자열이라 들고 있어도 됩니다). */
        static void appendSourceSuffixes( const AssetTypeDef& type, vector<string_view>& outListSuffix );
        /**
         * @brief @p path 를 @p type 의 저작 소스 이름으로 만듭니다 — 이미 그렇다면 그대로, 쿠킹본 · 확장자 없는 이름(`.scene.bin` · `.scene`)은 원본 접미사로
         *        바꾸고, 그 밖에는 원본 접미사(`.scene.xml`, 정의의 첫 저작 소스 접미사)를 붙입니다(끝의 `.xml` 은 겹치지 않게 그 자리에서).
         *        쿠킹하지 않는 종류면 그대로입니다.
         * @details 씬을 쓰는 자리(`SceneSubsystem::saveActiveScene`)가 이것을 지난다 — 저장 대화상자에 "level" 을 적거나 `.scene.bin` 을 다시
         *          저장해도 쿠커가 쿠킹하는 이름이 된다.
         */
        static string toSourcePath( string_view path, const AssetTypeDef& type );
        /**
         * @brief @p contentRoot 아래에서 쿠커가 구울 저작 소스를 경로순으로 @p outListSource 에 담습니다. 이름이 @p listSuffix 가운데 하나로 끝나는 파일만 담는다(대소문자 무시).
         * @details 쿠커(씬 · 내비 · VAT · 프리팹 · 로컬라이제이션)는 소스를 이것으로만 훑고, 빼는 규칙은 모두 여기 있다. 작업 도메인(`collectContentFiles`)과
         *          활성 게임이 싣는 팩(@p listActivePackRoot — 게임 팩과 그 의존 팩 `ContentPackList`, 비면 모든 게임) 밖의 `game/` 팩을 뺀다. 배포본은 활성 게임의 팩만 열고,
         *          다른 게임의 팩은 이 빌드에 없는 그 게임 모듈의 컴포넌트를 쓴다. 언리얼 쿡 커맨드렛도 대상 프로젝트의 콘텐츠만 모은다(`CollectFilesToCook`).
         *          목록은 부르는 쪽(쿠커)이 짓는다 — 이 층은 팩 매니페스트를 읽지 않는다(`IAssetKindSource` 와 같은 층 나눔).
         * @return 폴더를 훑지 못했거나, 훑은 파일이 콘텐츠 루트 아래 에셋 id 가 아니면(링크로 루트 밖에 닿았다) 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool collectFilesToCook( const AbsolutePath& contentRoot, const vector<string>& listActivePackRoot, const vector<string_view>& listSuffix,
                                                      vector<CookSourceFile>& outListSource );
    };
} // namespace sw
