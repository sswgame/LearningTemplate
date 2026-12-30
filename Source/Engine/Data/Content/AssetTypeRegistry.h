/**
 * @file AssetTypeRegistry.h
 * @brief 에셋 종류 하나의 정의(`AssetTypeDesc`)와 그 등록표입니다. 종류를 더하는 일은 등록 줄(`SW_ASSET_TYPE`, `AssetTypeAutoRegister.h`) 하나입니다.
 * @details 한 종류의 사실(접미사 · 쿠킹 역할 · 판 · 경로 규칙 · 로더 · 메모리 태그)을 여러 표에 따로 적으면 한쪽만 늘어난다. 그래서 파생하는 쪽(쿠킹 경로 `AssetCookPath`,
 *          판 검사, 팩 쿠커의 잔재 판정, 카탈로그 편집기, 공유 캐시)이 모두 이 표를 읽는다. 언리얼 `UAssetManager` 의 Primary Asset Type 설정 · 유니티 `ScriptableObject` 타입 목록에 해당한다(기억에 의존).
 *          - 경로 규칙은 접미사 표와 다르다: 접미사는 쿠킹 역할을 정하고, 경로 규칙(`AssetTypeDesc::PathRule`)은 접미사로 가를 수 없는 엔진 설정 파일(`ui_scale.xml`)을 가른다.
 *            게임 팩 데이터(카탈로그 · 게임 설정)는 경로 규칙 대신 팩 매니페스트가 선언한다(`_bPackDeclared` — 판정은 `IAssetTypeSource` 칸). 접미사로 가르는 카탈로그는 등록 줄이 그 접미사를 규칙으로도 건다(`withSuffixPathRule`).
 *            규칙이나 팩 선언이 있는 종류만 카탈로그 편집기 · 맵 검사에 나온다.
 *          - 로더는 등록 줄의 사본에만 있다: 헤더의 `kAssetType` 은 쿠킹이 쓰는 사실만 적고, .cpp 의 등록 줄이 `withLoader` · `withSuffixPathRule` 로 더한 사본을 표에 올린다(로더 함수는 기능의 .cpp 에 있다).
 *            로더가 필요한 쪽은 `findType` 으로 표에서 찾는다.
 *          - 접미사 우선순위는 이 표가 정렬로 가진다: 가장 긴 접미사가 먼저, 길이가 같으면 등록 순이다(`.scene.xml` 이 `.scene` 보다 먼저). 표의 적은 순서에 기대지 않는다.
 *          - 종류의 열쇠는 이름(`_name`)이다. 정의는 헤더의 `static constexpr` 라 DLL 마다 사본이 있을 수 있어 주소로 비교하지 않는다.
 *          - 등록 줄은 정의를 가진 기능의 .cpp 에 둔다. 공유 캐시가 있는 종류는 캐시 등록 줄(`SW_SHARED_ASSET_CACHE` · `SW_MODULE_SHARED_ASSET_CACHE`)이 같은 정의로 이 등록을 대신한다 —
 *            캐시의 종류 이름 · 로더가 이 정의 한 벌에서 나온다. 모듈 이미지의 종류는 모듈 등록이 붙이고 뗀다(`AssetTypeAutoRegister`).
 *          - 이름 · 접미사가 겹치는 등록은 표가 받지 않고 문제로 남긴다(`collectProblems` — `AssetTypeRegistryTest` 가 본다).
 *          - 에셋 파일 형식은 XML 이나 바이너리다. JSON 접미사는 쿠킹 입력(`CookSource` — 쿠킹이 바이너리로 바꾼다)만 받고,
 *            그대로 읽는 접미사(`Plain` · `Cooked`)로는 올리지 못한다(`isSuffixFormatAllowed`). JSON 은 도구 · 설정 데이터의 형식이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/MemoryTag.h"

#include "Engine/Base/EngineFwd.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 에셋 저작 XML 의 스키마 판(루트 속성 `formatVersion`)입니다. 없으면 세대 0 입니다. */
    using AssetFormatVersion = uint32;

    /** @brief 접미사 하나가 쿠킹에서 맡는 역할입니다. */
    ENUM()
    enum class AssetSuffixRole : uint8
    {
        Plain,       ///< 쿠킹하지 않는 에셋 파일(그대로 팩에 든다)
        CookSource,  ///< 쿠커가 쿠킹하는 저작 소스(쿠킹본은 `_cookedSuffix`)
        Cooked,      ///< 쿠커가 만든 쿠킹본 — 스테이징에만 있고, 소스 트리에 있으면 낡은 잔재다
        CookedAlias, ///< 확장자 없는 이름(`.scene`) — 쿠킹본 이름(`.scene.bin`)으로 읽는다
    };

    /** @struct AssetSuffix @brief 종류의 접미사 하나(소문자, 점 포함)와 그 역할 · 파일 형식입니다. */
    struct AssetSuffix
    {
        string_view     _text;
        AssetSuffixRole _role;
        /**
         * @brief 종류가 정하는 파일 형식 번호입니다(소리의 코덱 · 프리팹 원본의 XML/JSON). 읽는 쪽은 확장자 글을 다시 비교하지 않고 이 칸으로 디코더 · 읽기 함수를 고른다.
         * @details 언리얼 `UFactory::Formats` · Godot `ResourceFormatLoader::get_recognized_extensions` 처럼 확장자와 형식을 종류의 등록 데이터 한 곳에 둔다. 번호의 뜻은 종류의 열거형이다(`makeFormat` · `getFormat`).
         */
        uint8 _format{ 0 };

        template <typename E>
        [[nodiscard]] static constexpr uint8 makeFormat( E format )
        {
            return static_cast<uint8>( format );
        }
        template <typename E>
        [[nodiscard]] constexpr E getFormat() const
        {
            return static_cast<E>( _format );
        }
    };

    /**
     * @struct AssetTypeLoader
     * @brief 종류의 진짜 로더와 읽는 방식입니다. 검증 전용 로더는 없다 — 스키마 테스트와 카탈로그 편집기의 검사(`AssetTypeRegistry::validateLoad`)도, 공유 캐시(`SharedAssetCache`)도 같은 함수를 부른다.
     * @details 표는 형식을 모르므로 함수를 지운 꼴(`void*`)로 든다. 형식을 아는 쪽은 `of` · `with` 를 고르는 등록 줄뿐이고, 캐시는 같은 이름으로 인스턴스화한 자기 형식의 칸을 넘긴다.
     *          지운 형식은 표지(`_pTypeToken`)로 남겨 캐시가 자기 형식과 같은지 컴파일에서 본다(`SharedAssetCacheType`) — 이름만 같고 형식이 다르면 `loadInto` 가 다른 형식으로 던진다.
     */
    struct AssetTypeLoader
    {
        using LoadIntoFunction  = bool ( * )( const AssetID& assetID, void* pOutAsset );
        using CheckLoadFunction = bool ( * )( const AssetID& assetID );

        /** @brief 형식 @p TAsset 의 표지입니다. 주소만 쓴다(상수 식 안에서 견준다 — 모듈마다 사본이 생겨도 실행 중에는 견주지 않는다). */
        template <typename TAsset>
        static constexpr char kTypeToken = 0;

        LoadIntoFunction  _pLoadInto{ nullptr };          ///< 만들어 둔 에셋에 읽습니다(공유 캐시). 읽지 못하면 오류를 남기고 false 입니다
        CheckLoadFunction _pValidateLoad{ nullptr };      ///< 새 에셋에 읽어 보고 버립니다. 모르는 키 · 열거자 · 참조는 로더가 알리고 false 입니다
        MemoryTag         _memoryTag{ MemoryTag::Asset }; ///< 읽는 동안 거는 할당 태그
        const char*       _pTypeToken{ nullptr };         ///< `_pLoadInto` 가 받는 형식의 표지(`kTypeToken<TAsset>` 의 주소)

        /** @brief 이 로더가 형식 @p TAsset 을 읽으면 true 입니다(상수 식). */
        template <typename TAsset>
        [[nodiscard]] constexpr bool canLoad() const
        {
            return _pTypeToken == &kTypeToken<TAsset>;
        }

        /** @brief `bool TAsset::loadFromAsset( const AssetID& )` 로 읽는 종류입니다. */
        template <typename TAsset>
        [[nodiscard]] static constexpr AssetTypeLoader of( MemoryTag memoryTag = MemoryTag::Asset )
        {
            return with<TAsset, &loadFromAssetOf<TAsset>>( memoryTag );
        }

        /** @brief 문맥이 더 필요해 함수 @p pfnLoad 로 읽는 종류입니다. */
        template <typename TAsset, bool ( *pfnLoad )( const AssetID&, TAsset& )>
        [[nodiscard]] static constexpr AssetTypeLoader with( MemoryTag memoryTag = MemoryTag::Asset )
        {
            return AssetTypeLoader{ &loadInto<TAsset, pfnLoad>, &validateLoad<TAsset, pfnLoad>, memoryTag, &kTypeToken<TAsset> };
        }

    private:
        template <typename TAsset>
        [[nodiscard]] static bool loadFromAssetOf( const AssetID& assetID, TAsset& outAsset )
        {
            return outAsset.loadFromAsset( assetID );
        }

        template <typename TAsset, bool ( *pfnLoad )( const AssetID&, TAsset& )>
        [[nodiscard]] static bool loadInto( const AssetID& assetID, void* pOutAsset )
        {
            return pfnLoad( assetID, *static_cast<TAsset*>( pOutAsset ) );
        }

        template <typename TAsset, bool ( *pfnLoad )( const AssetID&, TAsset& )>
        [[nodiscard]] static bool validateLoad( const AssetID& assetID )
        {
            TAsset asset;
            return pfnLoad( assetID, asset );
        }
    };

    /**
     * @struct AssetTypeDesc
     * @brief 에셋 종류 하나의 정의입니다. 쿠킹이 쓰는 사실은 기능 헤더의 `static constexpr kAssetType` 에 두고, .cpp 의 `SW_ASSET_TYPE` 가 경로 규칙 · 로더를 더해 올립니다. 헤더 정의가 필요 없는 데이터 파일은 등록 줄에서 바로 만듭니다.
     */
    struct AssetTypeDesc
    {
        /**
         * @struct PathRule
         * @brief 데이터 파일 종류가 어느 경로의 파일인지 적은 선언입니다(접두 · 포함 · 접미, 대소문자 무시). 빈 칸은 보지 않습니다.
         * @details 함수로 적으면 에디터가 규칙을 보일 수 없고 두 종류가 같은 파일에 맞는지 따질 수 없다. 한 파일은 정확히 한 종류에만 맞아야 한다(`AssetTypeRegistry::collectPathMatches` 가 둘 이상이면 테스트가 진다).
         */
        struct SW_API PathRule
        {
            string_view _prefix{};   ///< 에셋 id 가 이것으로 시작해야 합니다(`game/`)
            string_view _contains{}; ///< 에셋 id 가 이것을 담아야 합니다(`/definitions/appearance/`)
            string_view _suffix{};   ///< 에셋 id 가 이것으로 끝나야 합니다(`.render2d.xml`)

            /** @brief 규칙이 하나도 없으면 true 입니다 — 어떤 파일에도 맞지 않습니다(카탈로그가 아닌 종류). */
            [[nodiscard]] constexpr bool isEmpty() const { return _prefix.empty() && _contains.empty() && _suffix.empty(); }
            /** @brief @p assetID 가 적힌 규칙에 모두 맞으면 true 입니다(대소문자 무시). */
            [[nodiscard]] bool matches( string_view assetID ) const;
        };

        string_view        _name{};                  ///< 종류 이름 — 로그 · 에디터 레이블 키 · 공유 캐시의 종류 이름. 등록된 종류끼리 겹치지 않는다(대소문자 무시)
        const AssetSuffix* _pSuffix{ nullptr };      ///< 접미사 목록(파일로 가르지 않는 종류는 nullptr)
        uint32             _suffixCount{ 0 };        ///< `_pSuffix` 의 수
        AssetFormatVersion _formatVersion{ 0 };      ///< 저작 XML 의 현재 판. 저장 형태가 호환되지 않게 바뀌면 올린다
        string_view        _cookedSuffix{};          ///< 쿠킹본 접미사(쿠킹하지 않는 종류는 빈 글)
        string_view        _excludeGroup{};          ///< 빌드 타깃이 패키지에서 뺄 수 있는 묶음(`Texture` · `ShaderBinary` · `Audio`). 없으면 빈 글 — 쿠킹 표의 `target_excluded_asset_types` 가 이 이름을 가리킨다
        PathRule           _pathRule{};              ///< 데이터 파일의 경로 규칙(`.render2d.xml`, 접미사가 있는 종류는 `withSuffixPathRule`). 이것도 팩 선언도 없으면 카탈로그 편집기에 나오지 않는다
        AssetTypeLoader    _loader{};                ///< 진짜 로더와 읽는 방식(등록 줄이 넣는다)
        const string_view* _pBuiltinName{ nullptr }; ///< 파일이 아니라 엔진이 만드는 에셋의 이름(내장 도형 `Cube`). 없으면 nullptr
        uint32             _builtinNameCount{ 0 };   ///< `_pBuiltinName` 의 수
        bool               _bPackDeclared{ false };  ///< 팩 매니페스트가 이 종류의 에셋을 선언한다(`<Data>` 줄). 경로로 가르지 않고 `IAssetTypeSource` 가 답한다
        PathRule           _runtimePath{};           ///< 파일이 아니라 실행 중에 만드는 자원의 경로 규칙(렌더 텍스처 `rendertarget/`). 비어 있으면 없다
        /**
         * @brief 합 종류를 이루는 종류들입니다(소리 참조 = 소리 파일 + 소리 그래프). 합 종류는 자기 접미사 없이 이 종류들의 경로를 받는다(`makeUnion`).
         * @details 언리얼 `USoundBase` 칸이 `USoundWave` · `USoundCue` 를 받는 자리다. 접미사를 한 벌 더 적으면 구성 종류에 형식을 더할 때 합 종류가 뒤처진다.
         */
        const AssetTypeDesc* const* _ppMemberType{ nullptr };
        uint32                      _memberTypeCount{ 0 }; ///< `_ppMemberType` 의 수

        /**
         * @brief 첫 접미사를 경로 규칙으로도 쓰는 사본입니다(등록 줄). 접미사로 가르는 데이터 파일이 카탈로그 편집기 · 맵 검사에 나온다.
         * @details 등록 줄이 접미사를 한 벌 더 적으면 접미사를 바꿀 때 편집기 목록만 옛 이름을 찾는다. 규칙은 등록 줄에서만 건다 — 전용 창이 모든 칸을 고치는 종류(기믹 그래프 · 행동 트리)는 걸지 않고, 일부 칸만 고치는 종류(스킬 트리 · 지역 그래프)는 건다.
         */
        [[nodiscard]] constexpr AssetTypeDesc withSuffixPathRule() const
        {
            SW_ASSERT( _suffixCount > 0 );
            AssetTypeDesc copy     = *this;
            copy._pathRule._suffix = _pSuffix[0]._text;
            return copy;
        }
        /**
         * @brief @p arrName 을 내장 에셋 이름으로 가진 사본입니다(헤더의 `kAssetType`).
         * @details 내장 이름은 철자 그대로만 맞는다(대소문자를 가리지 않으면 같은 에셋을 여러 철자로 적어 캐시 자리가 갈린다 — `PrimitiveMeshBuilder`). 모르는 이름은 받지 않는다.
         *          언리얼은 내장 도형을 엔진 콘텐츠의 진짜 에셋(`/Engine/BasicShapes/Cube`)으로, Godot 은 `PrimitiveMesh` 리소스로 둔다(기억에 의존) — 여기는 파일이 없으므로 종류가 이름 목록을 가진다.
         */
        template <uint32 Count>
        [[nodiscard]] constexpr AssetTypeDesc withBuiltinNames( const string_view ( &arrName )[Count] ) const
        {
            AssetTypeDesc copy     = *this;
            copy._pBuiltinName     = arrName;
            copy._builtinNameCount = Count;
            return copy;
        }
        /**
         * @brief 종류 이름의 널 끝 글입니다. 이름은 늘 문자열 리터럴 전체를 본다(`kAssetType` · 등록 줄). C 문자열을 받는 칸(에디터 등록 id · 캐시 종류 이름 상수)에 넘길 때 쓴다.
         * @details 리터럴의 일부를 이름으로 주면 단언에 걸리고, 상수식(`static constexpr kAssetTypeName`)에서는 컴파일 오류가 난다.
         */
        [[nodiscard]] constexpr const utf8* getNameText() const
        {
            // NOLINTNEXTLINE(readability-simplify-subscript-expr): 뷰 끝 바로 뒤의 널을 본다 — `operator[]` 에는 범위 밖 색인이다
            SW_ASSERT( _name.data() != nullptr && _name.data()[_name.size()] == '\0' );
            return _name.data();
        }
        /** @brief @p path 끝에 맞는 이 종류의 접미사입니다(가장 긴 것, 대소문자 무시). 없으면 nullptr 입니다. 표에 올라오지 않은 정의도 읽는다(도구 · 테스트). */
        [[nodiscard]] SW_API const AssetSuffix* findSuffix( string_view path ) const;
        /** @brief @p path 끝에 맞는 이 종류의 접미사 가운데 역할이 @p listRole 에 든 것입니다(가장 긴 것, 대소문자 무시). 없으면 nullptr 입니다. */
        [[nodiscard]] SW_API const AssetSuffix* findSuffix( string_view path, std::initializer_list<AssetSuffixRole> listRole ) const;
        /** @brief @p path 에서 역할이 @p listRole 에 든 이 종류의 접미사를 뗀 줄기입니다(`a/b.scene.xml` → `a/b`). 맞는 접미사가 없으면 빈 글입니다. */
        [[nodiscard]] SW_API string_view findStem( string_view path, std::initializer_list<AssetSuffixRole> listRole ) const;
        /**
         * @brief 곁 파일 경로입니다. @p path 의 접미사(역할이 @p listRole 에 든 것)를 @p companionSuffix 로 바꾼다(`a/b.scene.xml` → `a/b.navmesh`). 맞는 접미사가 없으면 빈 글입니다.
         * @details 곁 파일 이름 규칙을 쓰는 곳(내비 메시 · 프리로드 목록 · HLOD 메시)이 종류의 접미사를 따로 적지 않게 여기 하나에 둔다. 팩 쿠킹이 따라가는 등록은 `AssetCompanionRule` 이다.
         */
        [[nodiscard]] SW_API string makeCompanionPath( string_view path, std::initializer_list<AssetSuffixRole> listRole, string_view companionSuffix ) const;
        /** @brief 정의의 첫 저작 소스 접미사(`.scene.xml`)입니다. 새 파일 이름을 지을 때 쓴다. 쿠킹하지 않는 종류면 빈 글입니다. */
        [[nodiscard]] constexpr string_view findCanonicalSourceSuffix() const
        {
            for ( uint32 index = 0; index < _suffixCount; ++index )
            {
                if ( _pSuffix[index]._role == AssetSuffixRole::CookSource )
                    return _pSuffix[index]._text;
            }
            return {};
        }
        /** @brief @p name 이 이 종류의 내장 에셋 이름이면 true 입니다(철자 그대로). */
        [[nodiscard]] constexpr bool isBuiltinName( string_view name ) const
        {
            for ( uint32 index = 0; index < _builtinNameCount; ++index )
            {
                if ( _pBuiltinName[index] == name )
                    return true;
            }
            return false;
        }
        /** @brief @p rule 을 실행 중에 만드는 자원의 경로 규칙으로 가진 사본입니다(헤더의 `kAssetType`). 그런 경로도 이 종류의 참조로 받되 파일로 찾지 않는다. */
        [[nodiscard]] constexpr AssetTypeDesc withRuntimePath( const PathRule& rule ) const
        {
            AssetTypeDesc copy = *this;
            copy._runtimePath  = rule;
            return copy;
        }
        /** @brief 이 종류의 에셋인지 가를 수 있으면(접미사 · 경로 규칙 · 팩 선언 · 내장 이름 중 하나가 있으면) true 입니다. 가를 수 없는 종류는 타입 있는 참조의 대상이 될 수 없다. */
        [[nodiscard]] constexpr bool canIdentifyPath() const { return _suffixCount > 0 || _pathRule.isEmpty() == false || _bPackDeclared || _builtinNameCount > 0 || _memberTypeCount > 0; }
        /** @brief 팩 매니페스트가 선언하는 종류로 바꾼 사본입니다(헤더의 `kAssetType` — 접미사가 있는 카탈로그). */
        [[nodiscard]] constexpr AssetTypeDesc withPackDeclaration() const
        {
            AssetTypeDesc copy  = *this;
            copy._bPackDeclared = true;
            return copy;
        }
        /** @brief @p loader 를 로더로 가진 사본입니다(등록 줄). */
        [[nodiscard]] constexpr AssetTypeDesc withLoader( const AssetTypeLoader& loader ) const
        {
            AssetTypeDesc copy = *this;
            copy._loader       = loader;
            return copy;
        }
        /** @brief 접미사 · 쿠킹이 없는 데이터 파일 종류입니다(등록 줄). */
        [[nodiscard]] static constexpr AssetTypeDesc makeDataFile( string_view name, const PathRule& rule, const AssetTypeLoader& loader )
        {
            AssetTypeDesc def;
            def._name     = name;
            def._pathRule = rule;
            def._loader   = loader;
            return def;
        }
        /** @brief 팩 매니페스트가 선언하는 데이터 파일 종류입니다(카탈로그 · 게임 설정 — 등록 줄). 자리는 매니페스트의 `<Data>` 줄이다. */
        [[nodiscard]] static constexpr AssetTypeDesc makePackData( string_view name, const AssetTypeLoader& loader )
        {
            AssetTypeDesc def;
            def._name          = name;
            def._bPackDeclared = true;
            def._loader        = loader;
            return def;
        }
        /** @brief 종류 @p arrMember 의 합인 종류입니다(타입 있는 참조의 대상 — 표에 올리지 않는다). 접미사는 구성 종류의 것을 그대로 쓴다. */
        template <uint32 Count>
        [[nodiscard]] static constexpr AssetTypeDesc makeUnion( string_view name, const AssetTypeDesc* const ( &arrMember )[Count] )
        {
            AssetTypeDesc def;
            def._name            = name;
            def._ppMemberType    = arrMember;
            def._memberTypeCount = Count;
            return def;
        }
        /** @brief 파일 규칙 없이 공유 캐시로만 찾는 종류입니다(등록 줄). */
        [[nodiscard]] static constexpr AssetTypeDesc makeCacheOnly( string_view name, const AssetTypeLoader& loader )
        {
            AssetTypeDesc def;
            def._name   = name;
            def._loader = loader;
            return def;
        }
    };

    /**
     * @class AssetTypeRegistry
     * @brief 등록된 에셋 종류의 표입니다. 파일 머리말 참고. 정적 초기화와 모듈 적재 · 해제에서 고치고, 그 밖에서는 읽기만 합니다.
     * @details 올리기는 등록자(`AssetTypeAutoRegister`)가 든 구독 하나다. 이름이나 접미사가 이미 올라온 종류와 겹치면 올리지 않고 문제로 남기고, 구독이 풀리면 내린다.
     */
    REFLECT( DevReflect )
    class SW_API AssetTypeRegistry
    {
    public:
        /** @struct SuffixMatch @brief 경로가 맞은 접미사입니다. 맞은 것이 없으면 둘 다 nullptr 입니다. */
        struct SuffixMatch
        {
            const AssetTypeDesc* _pType{ nullptr };
            const AssetSuffix*   _pSuffix{ nullptr };

            bool isMatched() const { return _pType != nullptr; }
            /** @brief 맞은 접미사가 @p role 이면 true 입니다. */
            bool hasRole( AssetSuffixRole role ) const { return isMatched() && _pSuffix->_role == role; }
        };

        REFLECT_BODY( DevReflect );
        /** @brief 이름이 @p name 인 종류입니다(대소문자 무시). 없으면 nullptr 입니다. 받은 정의는 그 종류를 올린 모듈이 내려가기 전까지 삽니다. */
        static const AssetTypeDesc* findType( string_view name );
        /** @brief `collectPathMatches` 가 정확히 하나를 모으면 그 종류, 0 개(카탈로그가 아닌 파일)나 둘 이상(겹침 — 스키마 테스트가 잡는다)이면 nullptr 입니다. 목록을 만들지 않는다. */
        [[nodiscard]] static const AssetTypeDesc* findSingleMatch( string_view assetID );
        /** @brief 팩 매니페스트가 @p assetID 를 종류 @p def 로 선언했으면 true 입니다. 팩이 선언하는 종류가 아니면 false 이고, 칸이 없으면 멈춘다. */
        [[nodiscard]] static bool isDeclaredAs( string_view assetID, const AssetTypeDesc& def );
        /**
         * @brief @p def 의 진짜 로더로 @p assetID 를 읽어 보고 버립니다(메모리 태그를 겁니다). 카탈로그 편집기의 검사와 스키마 테스트가 부릅니다.
         * @return 로더가 없는 종류이거나 읽지 못하면 false 입니다(읽기 오류는 로더가 남긴다).
         */
        [[nodiscard]] static bool validateLoad( const AssetTypeDesc& def, const AssetID& assetID );

        /** @brief @p path 끝에 맞는 접미사입니다 — 가장 긴 것이 먼저, 길이가 같으면 등록 순이다. 대소문자는 가리지 않습니다. */
        static SuffixMatch findSuffix( string_view path );
        /** @brief @p path 의 접미사가 종류 @p def 의 것이면 true 입니다(이름으로 비교한다 — 정의는 DLL 마다 사본일 수 있다). 캐시가 "내 종류의 경로인가" 를 볼 때 씁니다. */
        static bool isPathOfType( string_view path, const AssetTypeDesc& def );
        /** @brief @p path 가 맞은 종류의 제외 묶음(`_excludeGroup`)입니다. 맞은 종류가 없거나 묶음이 없으면 빈 글입니다. */
        static string_view findExcludeGroup( string_view path );

    private:
        /**
         * @brief 경로 규칙이 @p assetID 에 맞거나 팩 매니페스트가 @p assetID 를 선언한 종류를 모두 모읍니다(비우고 채웁니다). 정상이면 0 개(카탈로그가 아닌 파일)나 1 개입니다.
         * @details 팩이 선언하는 종류가 올라와 있으면 `IAssetTypeSource` 칸에 묻는다 — 칸이 없으면 멈춘다(경로로 대신 가르지 않는다).
         */
        FUNCTION( TestCallable )
        static void collectPathMatches( string_view assetID, vector<const AssetTypeDesc*>& outListType );
        /** @brief 올라온 종류들입니다(올린 순서, 사본). */
        FUNCTION( TestCallable )
        static vector<const AssetTypeDesc*> collectTypes();
        /** @brief 올리지 못한 등록(겹친 이름 · 접미사 · JSON 으로 그대로 읽는 접미사)을 사람이 읽는 글로 @p outListProblem 에 더합니다. */
        FUNCTION( TestCallable )
        static void collectProblems( vector<string>& outListProblem );
    };
} // namespace sw

/**
 * @brief 팩 매니페스트가 선언하고 접미사 `.<type>.xml` 로도 가르는 카탈로그의 종류 선언입니다(클래스의 공개 구역에 적는다) — `kDataType` · `kArrAssetSuffix` · `kAssetType` 을 낸다.
 * @details 종류 이름을 한 번만 적는다. 매니페스트도 종류를 파일 접미사로 읽어(`ContentPackManifest::makeAssetType`) 이름과 접미사를 따로 적으면 그 종류를 찾지 못한다.
 *          접미사가 있어 매니페스트가 선언하지 않은 파일(편집 창이 여는 사본 · 모드 층 · 씬이 경로로 가리키는 표)도 이 종류로 가른다. 매니페스트 줄로만 읽는 종류는 `makePackData` 다.
 *          로더는 .cpp 의 등록 줄이 더한다(`SW_MODULE_SHARED_ASSET_CACHE` · `SW_ASSET_TYPE`).
 * @param type 종류 이름(따옴표 없이 — `SW_PACK_CATALOG_TYPE( beasthunt );`)
 */
#define SW_PACK_CATALOG_TYPE( type )                              \
    static constexpr const utf8*       kDataType         = #type; \
    static constexpr ::sw::AssetSuffix kArrAssetSuffix[] = {      \
        { "." #type ".xml", ::sw::AssetSuffixRole::Plain } \
    };  \
    static constexpr ::sw::AssetTypeDesc kAssetType = ::sw::AssetTypeDesc{ kDataType, kArrAssetSuffix, 1, 0, {}, {} }.withPackDeclaration()
