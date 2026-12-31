/**
 * @file AnimationSet.h
 * @brief 애니메이션 셋(`.animset.xml`)입니다. 이름 → 클립 표이고, 다른 셋을 바탕으로 차이만 적을 수 있습니다.
 * @details 캐릭터와 그래프는 경로가 아니라 셋의 이름으로 클립을 찾는다. 임포트한 클립은 모델마다 제 폴더에 있고(`ModelImporter`), 뼈는 이름으로 찾으므로
 *          (`AnimationClip::tryMakeTrackToBoneMap`) 스켈레톤이 달라도 나눠 쓴다.
 *          상용 엔진 비교(기억에 의존): 언리얼은 Animation Sequence 를 스켈레톤 에셋이 나눠 쓰게 하고 Animation Blueprint 가 슬롯 이름으로 고른다. 유니티는 Avatar 로 근육 공간을 나누고
 *          AnimatorOverrideController 가 "기반 + 바꾼 클립" 이다. 여기는 뼈 이름 일치로 나누고(Avatar 의 근육 공간 없음), 셋의 `_base` 가 오버라이드 컨트롤러 자리다 —
 *          그래프는 클립 이름(슬롯)만 적고 애니메이터의 셋이 내용을 정한다. 바탕은 공통 상속(`DataInheritance`, 이름이 열쇠)이고 쿠킹이 펼친다.
 *          `set` 은 부모가 아니라 줄 하나를 다른 셋에서 빌리는 믹스인이다(`_listRenderFeatureRef` 와 같은 까닭으로 합치지 않는다 — 여러 파일을 섞는다).
 */
#pragma once
#include "Core/Algorithm/CompareUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/set.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

namespace sw
{
    struct AssetComposer;

    class AnimationClip;
    class AnimationSet;
    class AssetID;
    class RetargetProfile;

    /**
     * @class AnimationSet
     * @brief 이름 → 클립 경로 표입니다. 읽을 때 `_base` · `set` 을 모두 펼쳐 표 하나로 둡니다.
     * @details 공유 캐시로 받은 셋은 줄마다 클립도 쥔다(언리얼 몽타주 · AnimSet 의 하드 참조). 셋이 준비됐으면 클립도 캐시에 있으므로, 이름으로 트는 쪽(페어드 · 래그돌 · 레이어 · 시퀀서)이
     *          플레이 중에 파일을 읽지 않는다.
     */
    class SW_API AnimationSet
    {
        friend struct AssetTypeLoader;

    public:
        /**
         * @struct Entry
         * @brief 펼친 셋의 한 줄입니다(이름은 소문자 — 애니메이터의 클립 이름 규칙).
         */
        struct Entry
        {
            string _name;
            string _clipPath;
            string _retargetProfile{};    ///< 구운 클립이면 그 프로필(비면 원본 그대로다)
            string _retargetSourceClip{}; ///< 구운 클립이면 원본 클립 경로(가져오기가 이것을 `_clipPath` 로 굽는다)
        };

        /** @brief 셋 파일의 확장자입니다. */
        static constexpr string_view kExtension = ".animset.xml";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `AnimationSet.cpp` 의 `SW_ASSET_TYPE`). */
        static constexpr AssetTypeDesc kAssetType{ "AnimationSet", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };
        /**
         * @brief `set` 사슬의 상한입니다. 넘으면 오류입니다.
         * @details 깊이는 사슬의 최대 길이다(`_base` 사슬은 `DataInheritance` 가 본다). 개수는 한 번 읽을 때 `set` 으로 여는 서로 다른 셋 파일 수이고,
         *          같은 파일은 한 번만 읽으므로 디스크 읽기 상한이기도 하다. 바이트는 셋 파일마다 문서 입구가 본다.
         */
        static constexpr ReadLimits kChainLimits{ 64, 0, 8 };

        /** @brief 이름의 클립 경로입니다(대소문자 무시). 없으면 nullptr 입니다. */
        [[nodiscard]] const string* findClipPath( const hashed_string& name ) const;
        /** @brief 이름순 표입니다. */
        [[nodiscard]] const set<Entry, Ascending<&Entry::_name>>& getEntries() const { return _uniqueEntry; }

        /** @brief 클립 한 줄을 넣습니다(임포트가 쓴다). 같은 이름이면 바꿉니다. */
        void setClip( string_view name, string_view clipPath );
        /** @brief 파일 글입니다(`path` 줄만 — 이미 펼친 표다). 이름순이라 같은 표는 같은 바이트입니다. */
        [[nodiscard]] string saveToString() const;

        /** @brief XML 을 읽고 `_base` · `set` 을 펼칩니다. 틀리면 오류를 남기고 false 이며 내용은 부르기 전 그대로입니다(`StagedRead::into`). */
        [[nodiscard]] bool loadFromDetachedText( string_view xml, string_view sourceLabel );
        /**
         * @brief 파일을 지금 읽어 이 객체를 채웁니다(공유 캐시를 거치지 않는 사본). 쿠킹 작업 · 가져오기 전용이고 클립은 읽지 않는다.
         * @details 쿠킹 작업(`CookJob`)은 범위 안의 에셋 읽기를 입력으로 기록하므로 캐시가 쥔 한 벌을 쓰면 입력이 빠진다 — 그래서 사본을 읽는 이름을 따로 둔다.
         *          런타임 · 에디터의 쓰는 쪽은 `SharedAssetCache<AnimationSet>::load` 로 한 벌을 쥔다.
         */
        [[nodiscard]] bool loadCopyFromAsset( const AssetID& assetID );

    private:
        /** @brief 한 번 읽는 동안 `set` 으로 연 셋들입니다. 같은 파일을 줄마다 다시 읽지 않고, 읽는 중인 파일을 다시 열면 순환으로 멈춘다. */
        struct ChainLoad;

        /** @brief 에셋 경로의 파일과 그 줄들의 클립을 읽습니다(워커). 못 읽은 클립은 클립 로더가 오류를 남기고 셋은 남는다. 종류의 로더(공유 캐시)만 부른다 — 쓰는 쪽은 `SharedAssetCache<AnimationSet>::load` 로 한 벌을 쥔다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief @p depth 번째 사슬 칸을 읽어 쌓습니다. 틀린 줄에서 멈추면 앞 줄이 남으므로 새 셋에만 부릅니다. */
        [[nodiscard]] bool parseChained( string_view xml, string_view sourceLabel, uint32 depth, const AssetComposer& context, ChainLoad& chain );
        /** @brief 셋 파일을 @p depth 번째 사슬 칸으로 읽습니다. 이미 읽은 파일은 @p chain 이 쥔 것을 돌려줍니다. 틀리면 nullptr 입니다. */
        [[nodiscard]] static const AnimationSet* loadChained( string_view path, uint32 depth, ChainLoad& chain );
        /** @brief 한 줄을 넣습니다. 같은 이름이 있으면 바꿉니다. */
        void insertEntry( Entry entry );

    private:
        set<Entry, Ascending<&Entry::_name>> _uniqueEntry; ///< 이름 글(`string_view`)로도 찾아 찾을 때 줄을 만들지 않는다
        /**
         * @brief 줄들의 클립입니다(이름순, `loadFromAsset` 만 채운다). 캐시의 표가 약한 참조라 쥐고만 있고 읽지 않는다.
         * @details 쓰는 쪽은 `SharedAssetCache<AnimationClip>` 에서 경로로 받는다 — 클립이 다시 읽혀도 여기의 옛 판이 아니라 새 판을 받는다.
         */
        vector<shared_ptr<const AnimationClip>> _listHeldClip;
    };

    /** @brief 애니메이션 셋을 경로로 나눠 줍니다("AnimationSet"). 같은 셋을 쓰는 캐릭터 백 명이 XML 을 백 번 읽지 않습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_API_EXTERN_TEMPLATE, AnimationSet );
} // namespace sw
