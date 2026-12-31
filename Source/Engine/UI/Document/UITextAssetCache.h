/**
 * @file UITextAssetCache.h
 * @brief 텍스트로 읽어 파싱하는 UI 에셋(문서, 스타일 시트)을 경로별로 보관하는 캐시의 공통 구현입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/Cache/AssetCacheBase.h"
#include "Engine/Data/Asset/Cache/AssetLoadTable.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AssetComposer;
    struct AssetTypeDesc;

    /** @brief 프리로드가 텍스트 에셋을 읽어 둔 뒤 그것이 가리키는 에셋을 마저 읽는 칸입니다(인자는 에셋 경로). */
    using UITextAssetPinnedDelegate = Delegate<void( string_view )>;

    /** @brief UI 에셋(문서, 스타일 시트)을 다시 읽어 바꿨다는 알림입니다(인자는 정규화한 경로). 화면 스택 · 오프스크린 화면 · 테마가 받아 화면을 다시 만들거나 맞춥니다. */
    using UIAssetReloadedDelegate = Delegate<void( string_view )>;
    /** @brief 다시 읽기 알림의 칸입니다(받는 쪽이 여럿이다 — 화면 스택 `UISubsystem` 과 오프스크린 화면 `UIOffscreenScreensSubsystem`). */
    using UIAssetReloadedEvent = MulticastDelegate<void( string_view )>;

    /**
     * @brief 텍스트 하나를 에셋으로 파싱합니다. 실패하면 오류(`<경로>:<줄>: <이유>`)입니다.
     * @details 에셋 타입은 가진 서브시스템만 안다. 공통 구현은 `shared_ptr<const void>` 로 보관하고, 가진 서브시스템이 자기 타입으로 되돌린다.
     *          @p context 는 캐시가 만든 합성 문맥이다(에셋 id = 경로, 변형이면 바꿔 끼운 태그) — 파서는 글을 이 문맥으로 합쳐 읽는다(`DataDocumentUtil::parseComposed`).
     */
    using UITextAssetParseFunction = expected<shared_ptr<const void>> ( * )( string_view text, string_view path, const AssetComposer& context );

    /**
     * @class UITextAssetCache
     * @brief 경로에서 파싱한 에셋을 찾아 나눠 주는 공통 구현입니다(문서 · 스타일 시트는 `UIDocumentCacheSubsystem`, 위젯 겉모습은 `UIWidgetSkinSubsystem` 이 값 멤버로 가집니다).
     * @details 텍스트는 메모리 텍스트(`registerMemoryText`, 테스트와 도구), 에셋(팩, `Content/`), 절대 경로 순서로 찾는다.
     *          실패는 캐시에 남기지 않는다(고치면 다음 요청이 다시 읽는다). 다시 읽기(`reload`)가 실패하면 기존 에셋을 그대로 두고 오류를 남긴다
     *          (실패가 화면을 지우지 않으며, 현지화 `reloadChangedFile` 과 같은 규칙이다).
     *          읽기(`loadAsset`)는 워커에서도 부른다(에디터 UI 미리보기의 미리 읽기). 나머지 — 다시 읽기 · 비우기 · 메모리 글 등록 · 프리로드 — 는 게임 스레드에서만 쓴다.
     *          변형: 같은 경로를 바꿔 끼운 태그(`AssetComposer::withTagOverride` — 에디터 UI 미리보기의 기기 견본)로 합친 에셋은 경로 + 태그를 열쇠로 따로 든다.
     *          글은 하나라 핫 리로드 · 태그 다시 읽기(`reload`)는 그 경로의 엔진 판과 변형을 모두 다시 읽고 알림은 한 번이다.
     *          언리얼 위젯 디자이너가 미리보기 기기마다 위젯을 따로 짓는 것과 같은 자리다(기억) — 게임 UI 가 쓰는 엔진 판은 그대로다.
     *          칸은 프리팹과 같은 공용 강한 참조 표(`AssetLoadTable`, `AssetRetention::Strong`)에 든다. 찾을 때마다 잡는 표의 잠금은 다툼 없는 잠금 하나이고,
     *          찾기마다 짓는 열쇠 문자열(`toCacheKey` · `makeKey`)보다 싸다. 읽기 · 파싱은 부른 스레드에서 끝나 진행 중 로드는 없다 — 두 스레드가 같은 칸을 함께 읽으면 먼저 넣은 쪽을 나눠 받는다.
     */
    REFLECT( DevReflect )
    class SW_API UITextAssetCache final : public AssetCacheBase
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 파싱한 에셋과 표를 세는 용도입니다. 읽기 · 다시 읽기가 이 태그 구간에서 돈다 — 문서를 처음 연 쪽(게임 · 에디터 미리보기)의 용도로 잡히지 않는다. */
        static constexpr MemoryTag kMemoryTag = MemoryTag::UI;

        /**
         * @param pAssetTypeName 레지스트리의 종류 이름("UIDocument")입니다.
         * @param pAssetLabel    오류와 로그 텍스트에 쓰는 이름("UI document")입니다.
         * @param pParse         텍스트를 에셋으로 바꾸는 파서입니다.
         */
        UITextAssetCache( const utf8* pAssetTypeName, const utf8* pAssetLabel, UITextAssetParseFunction pParse );
        ~UITextAssetCache() override;

        /**
         * @brief 다시 읽어 바꾼 에셋을 알리는 칸입니다(`add` 가 돌려준 구독을 든다). 그 에셋을 쓰는 화면을 가진 서비스(화면 스택 · 오프스크린 화면)가 저마다 건다.
         * @details 언리얼 `FCoreUObjectDelegates::OnObjectsReplaced` 처럼 받는 쪽이 여럿이라 한 칸 슬롯이 아니라 다중 칸이다.
         */
        UIAssetReloadedEvent& onReloaded() { return _onReloaded; }

        const utf8* getAssetTypeName() const override { return _pAssetTypeName; }
        bool        isCached( string_view relativePath ) const override;
        /**
         * @brief 프리로드(`AssetManager` 캐시 레지스트리의 `pinAsset`)를 이 캐시가 맡을 종류입니다. 부르지 않은 캐시는 맡지 않는다(시트를 따로 읽는 위젯 겉모습 캐시).
         * @param onPinned 읽은 뒤에 부릅니다(문서의 조각 · 시트). 비워도 됩니다.
         */
        void setPinType( const AssetTypeDesc& type, UITextAssetPinnedDelegate onPinned );
        /** @brief 맡은 종류의 경로면 엔진 판을 지금(부른 게임 스레드에서) 읽어 둡니다 — 로드 화면 · 셀 미리 읽기가 치러 처음 여는 프레임이 읽지 않는다. */
        AssetPin pinAsset( string_view relativePath ) override;
        /** @brief 에셋(엔진 판과 변형)을 다시 읽어 파싱합니다(에디터 핫 리로드 · 태그 다시 읽기). 하나라도 되면 바꾸고 알림을 한 번 부릅니다. 디바이스는 쓰지 않습니다. */
        [[nodiscard]] ReloadResult reload( const AssetID& assetID );
        /** @brief 에셋 태그 · 층이 바뀌어 다시 읽습니다(`AssetManager` 의 합성 다시 읽기 — 배포 구성에도 있다). 들고 있지 않으면 false 입니다. */
        bool   reloadComposed( string_view relativePath ) override;
        size_t getCachedCount() const override { return _table.countLive(); }
        /** @brief 읽어 둔 에셋마다 한 줄입니다. 파싱한 형식을 모르는 칸(`shared_ptr<const void>`)이라 CPU 바이트는 0 이다 — 그 몫은 메모리 태그(UI) 줄에 있다. */
        void collectMemoryEntries( vector<AssetMemoryEntry>& outListEntry ) const override
        {
            // 쥔 쪽은 칸이 아니라 안의 에셋을 받는다(`loadAsset`) — 쥔 수는 에셋의 것에서 칸이 쥔 하나를 뺀다.
            _table.forEachLive( [&outListEntry]( const string& key, const Entry& entry, uint32 /*referenceCount*/ )
            {
                const uint32 useCount = static_cast<uint32>( entry._asset.use_count() );
                outListEntry.push_back( AssetMemoryEntry{ key, 0, 0, useCount > 1 ? useCount - 1 : 0 } );
            } );
        }
        /** @brief 읽어 둔 에셋과 메모리 글을 모두 비웁니다. */
        void clear() override;
        /** @brief 도메인 아래 경로의 에셋(엔진 판과 변형)과 메모리 글을 뗍니다. */
        size_t evictDomain( string_view domain ) override;

        /**
         * @brief 에셋을 나눠 줍니다. 처음이면 읽고 파싱합니다. 실패하면 오류입니다.
         * @param tagOverride 엔진 태그에서 바꿔 끼울 축입니다(빈 집합이면 엔진 판 — 게임 UI 가 쓰는 것). 비지 않으면 변형으로 따로 듭니다.
         */
        expected<shared_ptr<const void>> loadAsset( string_view path, const AssetTagSet& tagOverride );
        /** @brief 파일 대신 읽을 텍스트를 경로에 등록합니다. 이미 읽어 둔 그 경로의 에셋은 버립니다. */
        void registerMemoryText( string_view path, string_view text );

    private:
        /** @brief 읽어 둔 에셋 하나입니다(엔진 판이거나 변형). */
        struct Entry
        {
            string                 _path{};        ///< 정규화한 경로
            AssetTagSet            _tagOverride{}; ///< 바꿔 끼운 태그(엔진 판이면 빈 집합)
            shared_ptr<const void> _asset{};
        };

        /** @brief 공용 표의 정책입니다. 열쇠는 `makeKey` 가 지은 그대로 넘긴다(경로 + 바꿔 끼운 태그). */
        struct EntryPolicy
        {
            using ValueType                            = const Entry;
            using LoadOperation                        = AssetLoadOperation; ///< 읽기 · 파싱이 동기라 진행 중 로드가 없다(`request` 를 부르지 않는다)
            static constexpr AssetRetention kRetention = AssetRetention::Strong;

            static string makeKey( string_view key ) { return string( key ); }
        };

        /** @brief 정규화한 경로 @p path 와 바꿔 끼운 태그의 열쇠입니다(엔진 판은 경로 그대로). */
        [[nodiscard]] static string makeKey( const string& path, const AssetTagSet& tagOverride );
        /** @brief 텍스트를 찾습니다(메모리, 에셋, 절대 경로 순서). */
        [[nodiscard]] bool readText( const string& key, const AssetID& assetID, string& outText ) const;
        /** @brief @p text 를 경로 @p path · 바꿔 끼운 태그 @p tagOverride 의 합성 문맥으로 파싱합니다. */
        [[nodiscard]] expected<shared_ptr<const void>> parseText( string_view text, string_view path, const AssetTagSet& tagOverride );
        /** @brief 파싱한 에셋 @p entry 를 열쇠 @p key 로 표에 넣고 표의 에셋을 돌려줍니다. @p generation 은 글을 읽기 앞에 받은 표의 세대다(그 뒤 비웠으면 넣지 않는다 — `AssetLoadTable::finishLoad`). */
        shared_ptr<const void> hold( const string& key, Entry entry, uint32 generation );

    private:
        AssetLoadTable<EntryPolicy>                        _table; ///< 열쇠(`makeKey`)에서 파싱한 에셋을 찾는 표입니다.
        mutable mutex                                      _memoryTextMutex;
        unordered_map<string, string> _mapPathToMemoryText SW_GUARDED_BY( _memoryTextMutex ); ///< 정규화한 경로에서 메모리 텍스트를 찾는 맵입니다.
        UIAssetReloadedEvent                               _onReloaded;
        const utf8*                                        _pAssetTypeName;
        const utf8*                                        _pAssetLabel;
        UITextAssetParseFunction                           _pParse;
        const AssetTypeDesc*                               _pPinType; ///< 프리로드가 맡기는 종류(맡지 않으면 nullptr)
        UITextAssetPinnedDelegate                          _onPinned;
        PROPERTY( NoSave )
        SW_DEV_MEMBER( DevCounter )
        _parseCount;
    };
} // namespace sw
