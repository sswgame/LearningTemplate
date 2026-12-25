/**
 * @file GlobalAssetPath.h
 * @brief 에셋을 가리키는 전역 변수의 C++ 형식(`GlobalAssetPath`)입니다 — 값은 참조 글(`guid:<32자>` 나 경로)이고, 읽을 때 색인으로 지금 경로를 풉니다.
 * @details 글 변수(`GlobalString`)는 값을 글 그대로 씬 열기 · 파이프라인 고르기에 넘겨 `guid:` 를 받지 못했다. 그래서 시나리오 `<Launch>` · 명령줄이 경로를 적었고 에셋을 옮기면 낡았다.
 *          받을 때 풀지 않는다: 명령줄은 색인(`AssetIndex`)을 걸기 전에 읽는다. 값은 적힌 글 그대로 두고(콘솔 · 프리셋 · 시나리오의 `<Launch>` 확인이 같은 글을 견준다) 쓰는 쪽이 `getPath` 로 읽는다.
 *          Core 는 색인을 모르므로 색인과 같은 층(Content)에 둔다. 저장 칸은 `GlobalString` 그대로라 관리자 · 에디터 · 명령줄은 글 변수로 다룬다.
 *          언리얼은 맵 인자를 `FSoftObjectPath` 로 받아 읽을 때 리다이렉터를 따라가고, Godot 은 `uid://` 를 `ResourceLoader` 가 읽을 때 푼다 — 여기도 읽을 때 푼다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"

namespace sw
{
    /**
     * @class GlobalAssetPath
     * @brief 에셋 참조 전역 변수입니다(`SW_GLOBAL_VARIABLE( sw::GlobalAssetPath, gv_x, "", "…" )`). 멤버를 더하지 않는다(저장 칸이 `GlobalString` 그대로다).
     */
    class GlobalAssetPath : public GlobalString
    {
    public:
        using Storage = GlobalAssetPath;

        using GlobalString::GlobalString;
        GlobalAssetPath() = default;

        /** @brief 적힌 글을 그대로 내는 바탕의 `get` 을 막습니다. 경로는 `getPath`, 값이 있는지는 `isEmpty` 로 본다. */
        string get() const = delete;
        /**
         * @brief 값이 가리키는 에셋의 지금 경로(에셋 id)입니다. 경로 글은 적힌 그대로이고 빈 값은 빈 글입니다.
         * @details GUID 참조가 틀렸거나 색인에 없으면 오류를 남기고 적힌 글을 돌려줍니다. 그 글로 읽는 쪽이 "없음" 으로 멈춘다(다른 에셋으로 대신하지 않는다 — `AssetIndex::toCacheKey` 와 같다).
         */
        [[nodiscard]] SW_API string getPath() const;
        /**
         * @brief `getPath` 와 같되 풀지 못하면 `AssetIndex::readReferenceText` 의 오류입니다(로그를 남기지 않는다).
         * @details 감시 값처럼 "없음" 을 값(0)과 갈라야 하는 쪽이 쓴다. `getPath` 가 돌려주는 적힌 글은 참조자 0 · 문서 불일치 0 으로 읽혔다.
         */
        [[nodiscard]] SW_API expected<string> readPath() const;
    };

    /** @brief 에셋 참조 변수입니다. 저장은 `GlobalString` 이다. */
    template <>
    struct GlobalVariableTraits<GlobalAssetPath>
    {
        using StorageType                         = string;
        static constexpr GlobalVariableType kType = GlobalVariableType::String;
    };
} // namespace sw
