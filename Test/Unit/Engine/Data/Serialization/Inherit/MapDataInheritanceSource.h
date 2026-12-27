/**
 * @file MapDataInheritanceSource.h
 * @brief 부모 글을 에셋 id → 글 표에서 읽는 테스트용 `DataInheritanceSource` 입니다. 디스크 · 에셋 색인 없이 `_base` 사슬을 짓는다.
 */
#pragma once
#include "Core/Container/unordered_map.h"

#include "Engine/Data/Serialization/Inherit/DataInheritance.h"

#include <utility>

namespace sw::test
{
    /**
     * @class MapDataInheritanceSource
     * @brief 표에 올린 id 만 읽고, 없는 id 는 false 입니다(빈 표는 "부모 파일 없음" 원천이다).
     */
    class MapDataInheritanceSource final : public DataInheritanceSource
    {
    public:
        /** @brief 설정(`EngineConfig.json` 의 `_dataInheritanceMaxDepth`)과 같은 깊이 상한입니다. */
        static constexpr uint32 kConfigMaxDepth = 8u;

        /** @brief 깊이 상한 @p maxDepth 를 싣습니다. `nullopt` 는 상한이 실려 오지 않은 읽기다(`DataInheritance.NoDepthLimit`). */
        explicit MapDataInheritanceSource( optional<uint32> maxDepth = kConfigMaxDepth )
            : DataInheritanceSource{ std::move( maxDepth ) }
            , _textMap{}
        {
        }

        /** @brief @p assetID 의 글을 @p text 로 둡니다. 같은 id 를 다시 주면 바꾼다. */
        void add( string_view assetID, string_view text ) { _textMap[string{ assetID }] = string{ text }; }

        [[nodiscard]] bool readText( string_view assetID, string& outText ) override
        {
            const auto it = _textMap.find( string{ assetID } );
            if ( it == _textMap.end() )
                return false;
            outText = it->second;
            return true;
        }

    private:
        unordered_map<string, string> _textMap;
    };
} // namespace sw::test
