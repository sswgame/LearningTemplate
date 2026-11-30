/**
 * @file BakeStageList.h
 * @brief 임포트 안 오프라인 굽기 단계의 목록입니다. 단계 판을 원본 해시에 섞은 결과가 그 단계를 부를 자격(`BakeStageKey`)을 냅니다.
 * @details 단계 함수(`MeshImpostor::bake` · `MeshFractureUtil::fracture` · `ModelImportGeometry::makeLODLevels` · `BodySurfaceTransfer::transfer`)는 첫 인자로
 *          `BakeStageKey<단계>` 를 받는다. 키는 `mixVersions` 가 돌려준 목록 값의 `makeKey` 에서만 나오고, `mixVersions` 는 단계마다 규칙 글 하나를 받아야 컴파일된다.
 *          그래서 단계를 부르려면 판과 규칙 글을 섞는 호출을 거쳐야 한다. 판(`static constexpr uint32 kBakeVersion`)이 없는 단계도 컴파일되지 않는다.
 *          임포트 실행 쪽은 스탬프 계산과 다른 때에 돌아 해시를 한 번 더 섞는다(규칙 글 몇 개 — 원본 바이트는 섞지 않는다). 섞는 글은 임포터의 함수 하나가 두 쪽에 같이 낸다.
 *          임포트 스탬프는 손으로 올리는 판을 쓴다(언리얼 DDC 버전 GUID · 유니티 ScriptedImporter version · Godot `get_format_version` 과 같은 꼴).
 *          쿠커는 코드 지문(`CookCodeDigest`)을 쓴다. 스탬프에 지문을 섞으면 ModelImport 주석 하나로 모든 모델을 다시 임포트하고, 쿠커는 다시 굽는 값이 DDC 조회뿐이라 지문이 맞다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Foundation/PassKey.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Hash/Hash.h"

#include <type_traits>

namespace sw
{
    template <typename... TStages>
    class BakeStageList;

    /**
     * @class BakeStageKey
     * @brief 굽기 단계 @p TStage 의 함수를 부를 자격입니다. 그 단계를 담은 `BakeStageList` 값의 `makeKey` 만 만듭니다.
     */
    template <typename TStage>
    class BakeStageKey : public PassKey
    {
        template <typename...>
        friend class BakeStageList;

        BakeStageKey() {} // `= default` 면 C++17 집합체라 밖에서 `{}` 로 만들 수 있다(PassKey.h)
    };

    /**
     * @class BakeStageList
     * @brief 한 임포터의 굽기 단계 목록과, 그 판을 섞은 원본 해시입니다(파일 머리말 참고). 값은 `mixVersions` 만 만든다.
     * @details 임포터마다 별칭 하나(`using … = BakeStageList<…>`)와 규칙 글을 내는 함수 하나를 두고, 스탬프 해시와 단계 호출이 그 함수의 결과를 쓴다.
     */
    template <typename... TStages>
    class BakeStageList
    {
        static_assert( ( std::is_same<decltype( TStages::kBakeVersion ), const uint32>::value && ... ), "a bake stage declares static constexpr uint32 kBakeVersion" );

    public:
        /**
         * @brief 단계마다 규칙 글과 판을 목록 순서로 원본 해시 @p hash 에 섞습니다. 규칙 글이 빈 단계(그 단계를 쓰지 않는 원본)는 섞지 않습니다.
         * @details 규칙 글 수가 단계 수와 다르면 컴파일되지 않는다. 한 단계의 판을 올리면 그 단계를 쓰는 원본의 해시만 바뀐다.
         */
        template <typename... TRuleTexts>
        [[nodiscard]] static BakeStageList mixVersions( uint64 hash, const TRuleTexts&... ruleTexts )
        {
            static_assert( sizeof...( TRuleTexts ) == sizeof...( TStages ), "one rule text per bake stage, in list order" );
            Hasher hasher{ hash };
            uint32 stageIndex = 0;
            ( mixStage( hasher, stageIndex++, TStages::kBakeVersion, string_view( ruleTexts ) ), ... );
            return BakeStageList{ hasher.finish() };
        }

        /** @brief 판을 섞은 원본 해시입니다. */
        uint64 getHash() const { return _hash; }

        /** @brief 목록에 든 단계 @p TStage 를 부를 키입니다. 목록에 없으면 컴파일되지 않습니다. */
        template <typename TStage>
        [[nodiscard]] BakeStageKey<TStage> makeKey() const
        {
            static_assert( ( std::is_same<TStage, TStages>::value || ... ), "add the stage to the importer's BakeStageList so its version is mixed into the source hash" );
            return BakeStageKey<TStage>{};
        }

    private:
        explicit BakeStageList( const uint64 hash )
            : _hash{ hash }
        {
        }

        /** @brief 단계 번호 · 규칙 글(길이와 함께) · 판을 섞습니다. 번호가 있어 판이 같은 두 단계 중 어느 쪽 글인지가 갈린다. */
        static void mixStage( Hasher& hasher, const uint32 stageIndex, const uint32 bakeVersion, string_view ruleText )
        {
            if ( ruleText.empty() )
                return;
            hasher.add( stageIndex );
            hasher.add( ruleText, TextCase::Exact );
            hasher.add( bakeVersion );
        }

    private:
        uint64 _hash;
    };
} // namespace sw
