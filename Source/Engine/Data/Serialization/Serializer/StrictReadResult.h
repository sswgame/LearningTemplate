/**
 * @file StrictReadResult.h
 * @brief 리플렉션 구조체를 엄격하게 읽은 결과입니다. 모르는 칸 · 읽지 못한 값 · 범위 밖 값 · 빠진 필수 칸을 모두 담고, 알리는 로그 id 는 한 벌입니다.
 * @details 만드는 쪽은 `XMLSerializer` · `JSONSerializer` 의 엄격한 `deserialize` 와 결과를 글로 옮기는 읽기(문화권 · 오브젝트 상태)다. 결과는 로그(`report`)나
 *          오류 값(`describe`)으로 옮기기만 한다. 언리얼 `FJsonObjectConverter` · 유니티 `JsonUtility.FromJsonOverwrite` 처럼 읽기 판정을 한 곳에 둔다.
 *          호출부마다 판정 순서와 로그 id 를 다시 적으면 한쪽만 고쳐 갈린다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Data/Serialization/Serializer/SerializeReadParams.h"

namespace sw
{
    struct TypeInfo;

    /** @brief 원문 걷기(`PropertyConstraints::collectSourceErrorsIn`)가 찾는, 읽은 값만 보고는 알 수 없는 오류입니다. */
    struct SourceContractErrors
    {
        vector<string> _listMissing{};     ///< 빠졌거나 빈 필수 칸의 경로(`_listBone[2]._parentIndex`)
        vector<string> _listRepeatedKey{}; ///< 앞 원소 · 항목과 열쇠가 같은 자리의 경로와 열쇠(`_listBone[2]._name="spine"`)
    };

    /**
     * @class StrictReadResult
     * @brief 엄격한 읽기 하나의 결과입니다. 문제가 하나도 없을 때만 읽은 것입니다.
     * @details 범위 밖 값은 읽기 공통 끝(`PropertyConstraints::isWithinDeclaredRanges`)이 칸마다 이미 알렸다 — 여기서는 결과(`Rejected`)만 든다.
     */
    class [[nodiscard]] SW_API StrictReadResult
    {
    public:
        StrictReadResult( const TypeInfo& typeInfo, SerializeReadResult result, vector<SchemaOrphanValue> listOrphan, SourceContractErrors sourceErrors );

        /** @brief 본문을 읽었고, 모르는 칸 · 읽지 못한 값 · 범위 밖 값 · 빠진 필수 칸 · 겹친 열쇠가 없으면 true 입니다. */
        [[nodiscard]] bool isRead() const noexcept;
        /**
         * @brief 문제를 모두 오류 로그로 알리고 `isRead()` 를 돌려줍니다. @p sourceName 은 어느 파일 · 오브젝트인지입니다.
         * @details 로그 id: 본문을 못 읽음 `Serialization.NotRead`, 모르는 칸 · 읽지 못한 값 `Serialization.OrphanValue`, 빠졌거나 빈 필수 칸 `Serialization.RequiredMissing`,
         *          겹친 열쇠 `Serialization.RepeatedKey`.
         *          범위 밖 값 하나가 다른 문제를 삼키지 않게 끝까지 알린다.
         */
        [[nodiscard]] bool report( string_view sourceName ) const;
        /**
         * @brief `report` 처럼 알리고 읽기 결과로 돌려줍니다. 엄격한 `deserialize` 의 끝입니다. @p sourceName 이 비면 타입 이름을 적습니다.
         * @return 본문을 못 읽었으면 `NotParsed`, 읽었는데 문제가 하나라도 남으면 `Rejected` 입니다.
         */
        [[nodiscard]] SerializeReadResult reportResult( string_view sourceName ) const;
        /** @brief 문제를 한 줄로 적습니다(오류 값으로 옮기는 쪽). 문제가 없으면 빈 글입니다. */
        [[nodiscard]] string describe() const;

    private:
        const TypeInfo*           _pTypeInfo;
        vector<SchemaOrphanValue> _listOrphan;
        SourceContractErrors      _sourceErrors;
        SerializeReadResult       _result;
    };
} // namespace sw
