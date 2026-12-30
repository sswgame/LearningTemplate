/**
 * @file AssetIndex.h
 * @brief 런타임의 GUID ↔ 에셋 id 색인(`AssetIndex`)과 참조 글 표기 `guid:<32자>` 입니다.
 * @details 정체성은 무작위 GUID(`AssetGUID`)이고 경로는 그 에셋이 지금 있는 자리일 뿐이다 — 참조는 GUID 를 적고(`AssetRef<T>` 의 저장 꼴), 읽을 때 이 색인으로 경로를 푼다.
 *          색인은 층을 마운트 순서(낮은 우선순위 먼저)로 합친다. 배포 구성은 마운트한 도메인 팩마다 `assetindex.xml`(`AssetPackIndex`)이 한 층이고, 개발 실행(느슨한 소스 트리)은
 *          저작 색인(`AssetIdentityScan::run`) 하나가 층이다(`AssetManager::ContentMount::mountContent` 가 건다). 뒤 층(패치 · DLC)의 줄이 앞 층의 같은 GUID 를 이기고, 한 층 안의 겹침은 오류다.
 *          언리얼 Asset Registry(팩 조각을 마운트마다 합친다), 유니티 Addressables 카탈로그, Godot 4 `ResourceUID`(uid:// → 경로 표)와 같은 자리다.
 *          언리얼 이름을 따르지 않은 것은 이 저장소에서 `…Registry` 가 코드 등록으로 채우는 표라서다(NamingCpp 끝말 표). 이 색인은 스캔 · 팩 색인을 합쳐 채운다.
 *          층이 Content(1)라 직렬화(`AssetRefBase`)가 읽는다 — 층을 읽고 합치는 일(팩 · 디스크)은 에셋 층(2)이 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Content/AssetGUID.h"
#include "Engine/Data/Content/AssetIDKey.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 색인 한 줄입니다 — 에셋 id 는 도메인부터 적은 전체 id(`engine/x.xml`)다. */
    struct AssetIndexEntry
    {
        AssetGUID _guid;
        string    _assetID;
    };

    /** @brief 참조 글 하나를 푼 것입니다(`AssetIndex::readReferenceText`). */
    struct AssetReferenceTarget
    {
        string              _path; ///< 지금 에셋 id(빈 글이면 "가리키지 않음")
        optional<AssetGUID> _guid; ///< 정체성 — 색인에 없는 경로 글이면 없음
    };

    /** @brief 정체성 대체 한 줄입니다(`AssetRedirect` 표의 `<IdentityRedirect>`) — `_from` 을 가리키는 참조는 `_to` 로 풀린다. */
    struct AssetIdentityRedirect
    {
        AssetGUID _from;
        AssetGUID _to;
    };

    /** @brief 합칠 층 하나입니다 — 팩 하나의 색인 또는 저작 색인. `_sourceName` 은 오류에 적는 이름이다. */
    struct AssetIndexLayer
    {
        string                        _sourceName;
        vector<AssetIndexEntry>       _listEntry;
        vector<AssetIdentityRedirect> _listRedirect{}; ///< 정체성 대체 줄

        /** @brief 한 층의 줄에 GUID · 경로(대소문자 무시) · 대체 줄의 옛 GUID 가 겹치지 않고 자기 자신으로 가는 대체 줄이 없으면 빈 결과, 아니면 그 까닭입니다. 합치기(`AssetIndex::merge`)와 팩 색인 글(`AssetPackIndex`)이 함께 쓴다. */
        [[nodiscard]] static expected<void> validateLines( const vector<AssetIndexEntry>& listEntry, const vector<AssetIdentityRedirect>& listRedirect );
    };

    /**
     * @class AssetIndex
     * @brief 합친 GUID ↔ 에셋 id 색인입니다(값 형식). 프로세스 표는 `install` 로 걸고 `resolve` 로 묻는다 — 읽기는 로드 워커 · IO 스레드에서도 온다.
     */
    REFLECT( DevReflect )
    class SW_API AssetIndex
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 참조 글 표기의 머리입니다 — `guid:` 뒤에 `AssetGUID` 글 표기(소문자 16진 32 자). Godot 4 `uid://` 자리다. */
        static constexpr string_view kReferencePrefix = "guid:";

        /**
         * @brief 층들을 마운트 순서(@p listLayer 의 앞이 낮은 우선순위)로 합칩니다.
         * @details 뒤 층의 줄이 같은 GUID 의 앞 줄을 이긴다(옮긴 에셋의 옛 경로는 비운다). 뒤 층이 앞 층의 다른 GUID 가 쓰던 경로를 가지면 그 앞 GUID 는 풀리지 않는다 —
         *          그 자리의 파일은 이제 다른 에셋이다. 한 층 안에서 GUID 나 경로(대소문자 무시)가 겹치면 고르지 않고 오류다.
         *          정체성 대체 줄은 뒤 층이 같은 옛 GUID 의 앞 줄을 이기고, 합친 줄이 순환하면 오류다. 한 층 안에서 옛 GUID 가 겹치거나 자기 자신으로 가는 줄도 오류다.
         */
        [[nodiscard]] static expected<AssetIndex> merge( const vector<AssetIndexLayer>& listLayer );

        /** @brief @p guid 의 에셋 id 입니다(복사). 그 GUID 의 에셋이 없으면 정체성 대체 줄을 따라간 에셋의 것이고, 그것도 없으면 없음입니다. */
        [[nodiscard]] optional<string> findPath( const AssetGUID& guid ) const;
        /** @brief 에셋 id @p assetID 의 GUID 입니다. 대소문자는 가리지 않습니다. 없으면 없음입니다. */
        [[nodiscard]] optional<AssetGUID> findGUID( string_view assetID ) const;
        /** @brief 색인의 에셋 수입니다. */
        [[nodiscard]] size_t getCount() const { return _mapGUIDToPath.size(); }

        // ------------------------------------------------------------------------------
        // 프로세스 표 — 에셋 매니저가 콘텐츠를 마운트할 때 건다(엔진 서비스 서브시스템이 든다). 엔진이 서기 전에는 비었다.
        // ------------------------------------------------------------------------------
        /**
         * @brief 다시 지은 색인 @p index 를 걸되, 지금 표가 건 뒤 받은 `record` · `move` 줄을 같은 차례로 그 위에 다시 적습니다. 있던 표를 돌려줍니다.
         * @details 에셋 매니저가 모드 적용 · 해제마다 층을 다시 합친다(`AssetManager::ContentMount::rebuildAssetIndex`). 소스 바닥 층은 기동 스캔을 다시 쓰고 쿠킹 층은 팩 색인이라
         *          에디터가 만들고 옮긴 에셋은 어느 층에도 없다 — `install` 로 바꾸면 그 줄이 사라져 옮긴 에셋의 GUID 참조가 옛 경로로 풀렸다.
         *          편집 줄이 팩 층보다 나중이라 같은 GUID 면 편집이 이긴다. 언리얼 Asset Registry 는 마운트된 경로만 더 훑고 표를 통째로 다시 짓지 않아 편집이 남는다.
         *          여기서는 층을 다시 합치는 구조를 두고 편집 줄만 이어 붙인다.
         */
        static AssetIndex installRebuilt( AssetIndex index );
        /**
         * @brief 프로세스 표에 한 줄을 적습니다 — 개발 실행에서 에셋이 새 정체성을 받았을 때(에디터 새로 만들기 · 복제 · 가져오기, `AssetIdentityRules::assignNewIdentity`).
         * @details 같은 GUID 의 옛 줄 · 같은 자리의 다른 GUID 는 `merge` 와 같은 규칙으로 비운다. 엔진 없이 도는 도구(표가 없다)에서는 할 일이 없다.
         */
        static void record( const AssetGUID& guid, string_view assetID );
        /** @brief 프로세스 표에서 @p oldAssetID 의 에셋을 @p newAssetID 로 옮깁니다(에디터 옮기기 · 이름 바꾸기 — GUID 는 그대로다). 그 경로가 색인에 없으면 false, 새 경로를 다른 에셋이 쓰고 있으면 오류를 남기고 false 입니다(덮어쓰면 그 에셋의 GUID 참조가 풀리지 않는다). */
        static bool move( string_view oldAssetID, string_view newAssetID );
        /** @brief 프로세스 표에서 @p guid 의 에셋 id 입니다. 표가 없거나 줄이 없으면 없음입니다. */
        [[nodiscard]] static optional<string> resolve( const AssetGUID& guid );
        /** @brief 프로세스 표에서 에셋 id @p assetID 의 GUID 입니다. 표가 없거나 줄이 없으면 없음입니다. */
        [[nodiscard]] static optional<AssetGUID> resolveGUID( string_view assetID );

        // ------------------------------------------------------------------------------
        // 참조 글 표기
        // ------------------------------------------------------------------------------
        /** @brief @p guid 의 참조 글(`guid:<32자>`)입니다. */
        [[nodiscard]] static string makeReferenceText( const AssetGUID& guid );
        /** @brief @p text 가 GUID 참조 꼴(`guid:` 로 시작)이면 true 입니다 — 뒤가 틀려도 true 다(부르는 쪽이 `parseReferenceText` 로 읽고 못 읽으면 오류로 멈춘다). */
        [[nodiscard]] static bool isReferenceText( string_view text );
        /** @brief GUID 참조 글 @p text 의 GUID 입니다. 머리가 없거나 뒤가 글 표기가 아니면 없음입니다(고쳐 읽지 않는다). */
        [[nodiscard]] static optional<AssetGUID> parseReferenceText( string_view text );
        /**
         * @brief 파일에 적힌 참조 글 @p text 를 풉니다 — GUID 참조는 지금 경로로, 경로 글은 색인에서 정체성을 찾아 둔다(없으면 경로만). 앞뒤 공백은 뺀다.
         * @details 참조를 읽는 칸(`AssetRef<T>` · `DataPath`)이 모두 이 함수를 지난다. 빈 글은 "가리키지 않음" 이다.
         * @return GUID 글이 틀렸으면 `InvalidArgument`, 색인에 없으면 `NotFound` 입니다(다른 에셋으로 대신하지 않는다).
         */
        [[nodiscard]] static expected<AssetReferenceTarget> readReferenceText( string_view text );
        /**
         * @brief 참조 글 · 경로 글 @p text 가 지금 가리키는 경로입니다. 풀 수 없으면 글 그대로다.
         * @details 화면에 보이기 · 캐시 키 · 상속 대상처럼 풀리지 않아도 이어 가는 곳이 쓴다. 실패 까닭이 필요하면 `readReferenceText` 다.
         */
        [[nodiscard]] static string toCurrentPath( string_view text );
        /**
         * @brief @p text 머리의 참조 토큰 — `guid:` 와 그 뒤에 이어지는 에셋 id 글자 전부입니다. @p text 는 `guid:` 로 시작해야 합니다.
         * @details 글 안에서 참조를 찾는 쪽은 32 자만 잘라 읽지 않고 이 토큰을 읽는다. 33 자 글의 앞 32 자를 참조로 받았다.
         */
        [[nodiscard]] static string_view takeReferenceToken( string_view text );
        /**
         * @brief 글 @p text 안의 GUID 참조(`guid:<32자>`)를 모두 지금 경로로 바꾼 글입니다 — 값이 참조 하나가 아니라 글인 칸(시나리오 `ExpectLog` 의 `contains`)이 쓴다.
         * @details 참조는 글자 경계(앞이 에셋 id 글자가 아닌 자리)에서 시작해 에셋 id 글자가 끝나는 자리까지다(`takeReferenceToken` — 바로 뒤의 `.` · `/` 도 틀린 참조다). 나머지 글은 그대로다.
         * @return 참조 하나라도 틀렸거나 색인에 없으면 `readReferenceText` 의 오류입니다(그 참조를 남기거나 다른 글로 대신하지 않는다).
         */
        [[nodiscard]] static expected<string> expandReferenceTexts( string_view text );
        /** @brief @p path 를 파일에 적을 참조 글입니다 — 정체성이 있으면 GUID 참조, 없으면 경로 글 그대로. `readReferenceText` 의 짝이다. */
        [[nodiscard]] static string makeReferenceText( string_view path, const optional<AssetGUID>& guid );
        /** @brief @p path 의 정체성을 색인에서 찾아 적을 참조 글입니다 — 글로 든 경로를 파일에 쓰는 자리가 쓴다. 정체성이 없으면 경로 글 그대로다. */
        [[nodiscard]] static string makeIndexedReferenceText( string_view path );

        /**
         * @brief 경로로 찾는 에셋 캐시(메시 · 프리팹 · 머티리얼 · 텍스처 · UI 글 · 물리 메시)의 키를 만드는 한 곳입니다 — 맵 키 꼴(`PathUtil::normalizePath`)로 접은 지금 경로다. GUID 참조 글도 받는다.
         * @details 캐시마다 접기를 따로 적으면 한쪽이 빠뜨려 같은 에셋이 두 칸에 올랐다. 키가 GUID 글이 아니라 경로인 까닭: 경로를 옮겨 적는 리다이렉트가 없어 경로와 GUID 가
         *          일대일이고, 키는 곧 읽을 에셋 id 이자 파일 감시 사건의 이름이다(Godot 도 uid 를 경로로 풀어 경로로 ResourceCache 를 찾는다). GUID 키면 모든 조회가 색인 잠금을 한 번 더 탄다.
         */
        [[nodiscard]] static string toCacheKey( string_view path );

    private:
        friend class AssetIndexSubsystem;

        /** @brief 건 뒤의 편집 한 줄을 적고 편집 기록에 남깁니다. 이미 그 줄이면 기록하지 않는다(파일 감시가 같은 줄을 거듭 적는다). */
        void assignAndRecord( const AssetGUID& guid, string_view assetID );
        /** @brief @p previous 의 편집 기록을 같은 차례로 이 색인에 다시 적고 그 기록을 넘겨받습니다(`installRebuilt`). */
        void replayRecords( AssetIndex& previous );
        /** @brief @p index 를 프로세스 표로 걸고 있던 표를 돌려줍니다 — 테스트가 잠시 바꾼 표를 되돌린다. 비우려면 빈 색인(`AssetIndex{}`)을 건다. */
        FUNCTION( TestCallable )
        static AssetIndex install( AssetIndex index );
        /** @brief 한 줄을 적습니다 — 같은 GUID 의 옛 자리와 같은 자리의 다른 GUID 를 비운다(`merge` · `record` · `move` 가 함께 쓴다). */
        FUNCTION( TestCallable )
        void assign( const AssetGUID& guid, string_view assetID );

    private:
        unordered_map<AssetGUID, string>     _mapGUIDToPath;
        unordered_map<AssetIDKey, AssetGUID> _mapPathToGUID; ///< 키는 접은 에셋 id
        unordered_map<AssetGUID, AssetGUID>  _mapRedirect;   ///< 정체성 대체(옛 GUID → 끝 GUID, 사슬은 합칠 때 접는다)
        vector<AssetIndexEntry>              _listRecorded;  ///< 건 뒤 `record` · `move` 로 적은 줄(차례대로). `install` 은 표째 바꿔 함께 바뀌고 `installRebuilt` 는 새 표로 넘긴다
    };
} // namespace sw
