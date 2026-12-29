/**
 * @file AssetComposition.h
 * @brief 합성의 로드 단계(로드 축 조건 · 덮어쓰기 층)가 남기는 기록과, 덮어쓰기 층의 목록입니다.
 * @details - 덮어쓰기 층(`AssetLayers`): 순서 있는 층 뿌리 목록이다. 에셋 `X` 의 층 파일은 `<뿌리>/X` 이고 루트 `_base` 에 원본 `X` 를 적은 차이다(없거나 다른 에셋이면 읽기 오류).
 *            언리얼 팩 우선순위 · Composite Data Table, 유니티 Addressables 의 콘텐츠 갱신과 같은 자리이고(기억에 의존), 파일 통째 교체(팩 우선순위)와 달리 다른 칸만 적는다.
 *          - 기록(`AssetComposition`): 에셋 id 로 읽은 합성마다 그 결과가 무엇에 기댔는지(로드 축 태그 · 층)를 적는다. 세 곳이 읽는다 —
 *            (1) 태그 · 층이 바뀌면 기댄 에셋을 다시 읽을 목록(`takePendingReload`, 에셋 매니저가 프레임마다 비운다), (2) 합성 해시 대조(`collectTagDependentChanges` · `AssetDigestComparer` — 서버와 다르면 거절),
 *            (3) 테스트. 기대지 않은 합성도 해시를 든다 — 서버가 층 없이 읽은 표를 클라이언트가 층을 얹어 읽으면 서버 쪽은 기댄 것이 없어도 대조해야 한다.
 *          층 목록과 기록의 주인은 코어 범위의 콘텐츠 루트(`ContentRootSubsystem`)다 — 엔진 코드는 `engine::EngineScopeUtil::getSubsystem<AssetComposition>()` 로 닿는다(예전 함수 정적 상태는 감춘 싱글턴이었다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AssetIdentityRules;

    /**
     * @struct AssetLayers
     * @brief 덮어쓰기 층의 이름 규칙입니다. 층 목록 자체는 기록(`AssetComposition::setLayers`)이 든다.
     */
    struct SW_API AssetLayers
    {
        /** @brief 층 @p root 에서 에셋 @p assetID 의 층 파일 id 입니다. */
        [[nodiscard]] static string makeLayerAssetID( string_view root, string_view assetID );
    };

    /** @brief 접속 대조의 한 줄입니다(에셋 id 와 합성 결과의 해시). */
    struct AssetDigestEntry
    {
        string _assetID{};
        uint64 _hash{ 0 };
    };

    /**
     * @class AssetComposition
     * @brief 로드 단계 합성의 기록과 덮어쓰기 층 목록입니다. 로드 워커와 게임 스레드가 함께 부르므로 잠금으로 지킵니다.
     */
    REFLECT( DevReflect )
    class SW_API AssetComposition
    {
    public:
        /**
         * @class ReadGeneration
         * @brief 읽기를 시작할 때 본 변경 세대입니다(`AssetComposition::beginRead`). 기록 함수는 이것을 받는다.
         * @details 읽기는 태그 · 층 · 교체 표를 시작에 보고 끝에 기록한다. 그 사이에 온 변경 알림은 아직 기록이 없는 에셋을 다시 읽을 목록에 올리지 못한다.
         *          그래서 기록이 세대를 대조해 스스로 목록에 오른다. 세대 없이 기록하는 호출은 컴파일되지 않는다.
         */
        class ReadGeneration
        {
        public:
            ReadGeneration() = delete;

        private:
            friend class AssetComposition;
            explicit ReadGeneration( uint64 generation )
                : _generation{ generation }
            {
            }

        private:
            uint64 _generation;
        };

        REFLECT_BODY( DevReflect );
        AssetComposition();
        ~AssetComposition();
        AssetComposition( const AssetComposition& )            = delete;
        AssetComposition& operator=( const AssetComposition& ) = delete;

        /**
         * @brief 층 목록을 바꿉니다(아래 층이 먼저, 위 층이 나중에 얹는다). 뿌리는 에셋 id 폴더(`game/layers/<팩>/night`)입니다. 바뀐 층에 파일이 있던 · 있는 에셋은 다시 읽을 목록에 오릅니다.
         * @details 게임 팩 설정(`PackEngineSettings::_listAssetLayer`)이 기동 때 넣고, DLC · 모드 팩을 올리는 쪽이 늘린다.
         * @return 뿌리가 비었거나 겹치면 오류를 남기고 false 입니다(목록을 바꾸지 않는다).
         */
        [[nodiscard]] bool setLayers( const vector<string>& listRoot );
        /** @brief 지금 층 목록입니다(사본). 층 목록을 읽는 길은 이것 하나라, 읽기 기록 중이면 문맥을 본 읽기로 적는다(`AssetReadTrace::recordContextRead`). */
        [[nodiscard]] vector<string> getLayers() const;
        /**
         * @brief 데이터 상속 사슬의 깊이 상한 사본을 바꿉니다(`EngineConfig::_dataInheritanceMaxDepth`). 게임 스레드만 부른다 — 에셋 매니저가 기동과 설정 다시 읽기 알림에서 뜬다.
         * @details 로드 워커는 설정을 직접 읽지 않는다(제자리 덮기의 울타리는 렌더 스레드만 기다린다). 읽기마다 이 사본을 싣는다(`DataInheritanceAssetSource`).
         */
        void setInheritanceMaxDepth( uint32 maxDepth );
        /** @brief 데이터 상속 사슬의 깊이 상한 사본입니다. 아직 뜨지 않았으면 없음이고, 읽는 쪽은 오류로 진다(`DataInheritance.NoDepthLimit`). */
        [[nodiscard]] optional<uint32> findInheritanceMaxDepth() const;
        /**
         * @brief 저장이 쓰는 정체성 규칙의 사본을 둡니다. 소스 트리 기동이 규칙 파일을 읽은 직후 한 번 넣는다(`EngineDefaultAssetsSubsystem`).
         * @details 규칙 파일은 에셋 층이 읽고(`AssetIdentityProjectRules`) 이 층은 설정을 모른다. 깊이 상한(`setInheritanceMaxDepth`)과 같은 길이다.
         */
        void setIdentityRules( const AssetIdentityRules& rules );
        /**
         * @brief 글 @p text 를 디스크 @p absPath 에 씁니다. 새 파일은 새 GUID 의 `.meta` 를 함께 받는다(`AssetIdentityRules::writeAssetText`).
         * @return 쓰지 못했거나 규칙이 없으면(패키지 · 기동 전) 오류를 남기고 false 입니다. 정체성 없이 쓰지 않는다.
         */
        [[nodiscard]] bool writeAssetText( const AbsolutePath& absPath, string_view text ) const;
        /** @brief 읽기를 시작합니다. 태그 · 층 · 교체 표를 보기 전에 부르고, 받은 값을 기록 함수에 넘깁니다. */
        [[nodiscard]] ReadGeneration beginRead() const;
        /**
         * @brief 에셋 id 로 읽은 합성 하나를 적습니다(`AssetComposer`). @p readGeneration 뒤에 변경 알림이 왔으면 이 에셋을 다시 읽을 목록에 올립니다.
         * @param listLoadTag 결과가 기댄 로드 축 태그(조건이 참이었든 거짓이었든 값이 바뀌면 결과가 바뀔 수 있다)
         * @param bLayered 덮어쓰기 층 파일을 얹었다
         */
        void record( ReadGeneration readGeneration, string_view assetID, const vector<string>& listLoadTag, bool bLayered, string_view composedText );
        /** @brief 경로 교체(`AssetRemap`)가 @p assetID 를 고를 때 로드 축 태그 @p listLoadTag 를 물었다고 적습니다. 그 태그가 바뀌면 다시 읽는다(같은 id 의 합성이 지우지 않게 합성 기록과 따로 든다). */
        void recordRemap( ReadGeneration readGeneration, string_view assetID, const vector<string>& listLoadTag );
        /**
         * @brief 바꿔 끼운 태그로 합친 변형(`AssetComposeContext::withTagOverride`)이 로드 축 태그 @p listLoadTag 를 물었다고 적습니다. 그 태그가 바뀌면 그 id 를 다시 읽는다.
         * @details 변형은 엔진 태그로 읽은 결과가 아니어서 합성 기록 · 접속 대조에 들지 않고 다시 읽기 의존만 따로 든다. 변형만 읽은 에셋(미리보기만 연 화면)도 엔진 태그가 바뀌면 다시 읽힌다.
         */
        void recordVariant( ReadGeneration readGeneration, string_view assetID, const vector<string>& listLoadTag );
        /** @brief 태그가 바뀌었습니다. 그 태그에 기댄 에셋을 다시 읽을 목록에 올립니다(`AssetTags`). */
        void notifyTagsChanged( const vector<string>& listChangedTag );
        /** @brief 경로 교체 표에서 @p listAssetID 의 줄이 바뀌었습니다. 그 id 의 교체 의존을 버리고 다시 읽을 목록에 올립니다(`AssetRemap`). */
        void notifyRemapChanged( const vector<string>& listAssetID );
        /** @brief 다시 읽을 에셋 id 를 꺼냅니다(비우고 채웁니다. 이름 순). 에셋 매니저가 틱 밖에서 부릅니다. */
        void takePendingReload( vector<string>& outListAssetID );
        /**
         * @brief @p inoutRevision 뒤에 결과가 새로 생기거나 바뀐, 로드 축 · 층에 기댄 합성의 대조 목록입니다(비우고 채웁니다. id 순). 클라이언트가 접속 뒤에 읽은 에셋을 서버에 알린다.
         * @param inoutRevision 지난번에 받은 번호(처음은 0 — 모두). 지금 번호로 고쳐 둡니다.
         */
        void collectTagDependentChanges( uint64& inoutRevision, vector<AssetDigestEntry>& outListEntry ) const;
        /** @brief `collectTagDependentChanges` 와 같되 기대지 않은 합성도 넣습니다. 서버가 자기 합성을 받아 둔 상대의 줄과 맞댄다(`AssetDigestComparer`). */
        void collectAllChanges( uint64& inoutRevision, vector<AssetDigestEntry>& outListEntry ) const;
        /**
         * @brief 상대가 보낸 한 줄(@p entry)이 이 프로세스의 합성과 다르면 true 입니다. 이 프로세스가 그 에셋을 에셋 id 로 합성하지 않았으면 false 입니다(대조할 것이 없다).
         * @details 서버가 읽지 않는 에셋(전용 서버의 시각 효과)는 대조하지 않는다 — 서버가 든 게임플레이 데이터만 갈린다. 그래서 품질 축이 시각 값만 바꾸면 접속이 되고, 시뮬레이션 값을 바꾸면 거절된다.
         */
        [[nodiscard]] bool isDigestMismatch( const AssetDigestEntry& entry ) const;
        /** @brief @p assetID 를 덮어쓰기 층을 얹어 합성했으면 true 입니다(저장이 층 값을 원본에 박지 않게 묻는다). */
        [[nodiscard]] bool isLayered( string_view assetID ) const;
        /**
         * @brief 도메인 @p domain 아래 에셋(`<domain>/…`)의 기록 · 다시 읽기 의존 · 다시 읽을 목록을 지웁니다. 붙인 디스크 도메인을 뗄 때 `AssetPaths::unmountDiskDomain` 이 부른다.
         * @details 뗀 도메인의 id 는 더 풀리지 않는다. 기록이 남으면 접속 대조가 그 줄을 보내고, 층 · 태그가 바뀔 때 없는 에셋을 다시 읽으려 한다.
         */
        void removeDomain( string_view domain );
        /** @brief 도메인 @p domain 아래 에셋(`<domain>/…`)의 기록 · 다시 읽기 의존 수입니다. 단위 실행기가 테스트 도메인 기록을 남긴 케이스를 찾는다(`TestCaseStateSnapshot`). */
        [[nodiscard]] uint64 countUnderDomain( string_view domain ) const;

        /** @brief 상태 전부(층 목록 · 기록 · 다시 읽을 목록)입니다. 이름만 공개다(.cpp 의 내부 도우미가 받는다) — 잠금 · 해시 맵이 헤더로 새지 않게. */
        struct State;

    private:
        /** @brief 기록을 모두 지웁니다(테스트). 층 목록 · 깊이 상한 · 정체성 규칙은 그대로다. */
        FUNCTION( TestCallable )
        void clear();
        /** @brief 층 목록이 바뀌었습니다. 층을 얹었던 에셋과 새 층에 파일이 있는 에셋을 다시 읽을 목록에 올립니다(`AssetLayers`). */
        FUNCTION( TestCallable )
        void notifyLayersChanged( const vector<string>& listRoot );

    private:
        unique_ptr<State> _pState;

        SW_SUBSYSTEM_SLOT( AssetComposition, Required, GameVisible );
    };

    /**
     * @class AssetDigestComparer
     * @brief 서버가 상대(연결)마다 받은 합성 줄을 들고 자기 합성과 맞댑니다. 게임 스레드에서만 부릅니다.
     * @details 접속 때 한 번만 맞대면 붙은 뒤에 읽은 에셋 · 바뀐 태그는 대조되지 않는다. 그래서 어느 쪽이 나중에 읽든 만나게 줄을 들고 있는다 — 상대 줄이 오면 자기 합성과, 자기 합성이 바뀌면 받아 둔 줄과 맞댄다.
     *          어긋나도 바로 끊지 않고 유예를 둔다. 복제되는 태그(서버가 켠 데이터 레이어)는 양쪽이 다른 프레임에 바뀌어 잠깐 어긋나는 것이 정상이다. 언리얼은 패키지 지문을 접속 때만 대조한다(기억에 의존).
     */
    class SW_API AssetDigestComparer
    {
    public:
        /** @brief 유예가 지나도 어긋난 한 줄입니다(`AssetDigestComparer::update`). */
        struct Mismatch
        {
            int32  _peer{ 0 };
            string _assetID{};
        };

        static constexpr uint32 kMaxLinesPerPeer = 4096; ///< 상대 하나가 들게 하는 줄 수 상한(신뢰 경계 — 상대가 보내는 대로 메모리를 쓰지 않는다)

        /** @brief @p composition 은 이 프로세스의 합성 기록이다(이것보다 오래 산다). */
        explicit AssetDigestComparer( const AssetComposition& composition );
        ~AssetDigestComparer();
        AssetDigestComparer( const AssetDigestComparer& )            = delete;
        AssetDigestComparer& operator=( const AssetDigestComparer& ) = delete;

        /**
         * @brief 상대가 보낸 줄을 받아 둡니다. 같은 id 는 새 값으로 바꿉니다.
         * @return 상대의 줄이 상한을 넘으면 받지 않고 false 입니다(부르는 쪽이 끊는다).
         */
        [[nodiscard]] bool addPeerLine( int32 peer, const AssetDigestEntry& entry, MonotonicNanoseconds now );
        /** @brief 연결이 닫혔습니다. 그 상대의 줄을 버립니다. */
        void removePeer( int32 peer );
        /**
         * @brief 자기 합성의 변화를 받아 맞대고, 어긋난 지 @p grace 가 지나도 어긋난 줄을 @p outListMismatch 에 더합니다.
         * @details 내보낸 줄은 어긋난 때를 비웁니다(부르는 쪽이 끊고 `removePeer` 한다). 상대 · id 순으로 더합니다.
         */
        void update( MonotonicNanoseconds now, Duration grace, vector<Mismatch>& outListMismatch );
        /** @brief 모두 비웁니다(세션 종료). */
        void clear();

        /** @brief 상대별 줄 표입니다(상대 → 에셋 id → 줄). 이름만 공개다(해시 맵이 헤더로 새지 않게). */
        struct PeerTable;

    private:
        const AssetComposition& _composition;
        unique_ptr<PeerTable>   _pTable;
        uint64                  _revision; ///< 자기 합성을 어디까지 맞댔는가(`AssetComposition::collectAllChanges`)
    };
} // namespace sw
