/**
 * @file RenderGraphImportedResourceTable.h
 * @brief 그래프 밖에서 사는 자원(이름 · 뷰 칸) → RHI 핸들 · 처음 접근 표입니다. 프레임 그래프의 레벨 콜백이 전이를, 패스 몸통이 핸들을 여기서 찾는다.
 * @details 언리얼 RDG 의 `RegisterExternalBuffer` 가 돌려주는 버퍼 참조, 유니티 RenderGraph `ImportBuffer` 자리다. 주인(HZB · 컬링 인자 · 라이트 그리드 · 입자)이
 *          프레임 시작에 등록하고, 패스는 선언한 접근 핸들로만 핸들을 받는다(`RenderGraphPassContext::getBuffer`). 프레임 패스 하나가 모든 뷰를 도므로 한 이름은
 *          뷰마다 칸(`slot`: 주 시점 0, 추가 뷰 1 부터)을 가진다. 등록하지 않은 이름은 그래프가 전이를 추론해도 아무것도 내지 않는다. 그 프레임에 일하지 않는 자원이다
 *          (등록 조건이 곧 실행 조건 — 패스 몸통은 `RenderGraphPassContext::isRegistered` 로 본다). 뷰 그래프도 같은 표 한 벌을 뷰마다 다시 채워 쓴다
 *          (`FrameRecorder::registerViewResources` — 칸 0 이 지금 뷰, 이름은 `ViewGraphResource`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"

namespace sw
{
    struct RHIStructuredBuffer;

    /**
     * @class RenderGraphImportedResourceTable
     * @brief 프레임 그래프 자원의 RHI 핸들 표입니다. 파일 머리말 참고. 렌더 스레드에서만 쓴다(레벨 콜백 · 패스 몸통은 등록이 끝난 뒤 읽기만 한다).
     */
    class SW_API RenderGraphImportedResourceTable
    {
    public:
        /** @brief 등록 하나입니다. 핸들은 `_viewable` 에 따라 버퍼 또는 텍스처의 packed 값이다 — 읽을 때는 종류별 접근자(`getBuffer` · `getTexture`)로만 꺼낸다. */
        struct Entry
        {
            hashed_string           _name;
            uint32                  _slot{ 0 };
            uint64                  _handle{ 0 }; ///< packed 값(종류는 `_viewable`)
            RenderGraphViewableType _viewable{ RenderGraphViewableType::Buffer };
            RenderGraphAccess       _initialAccess{ RenderGraphAccess::ShaderRead }; ///< 그래프 실행의 시작이자 끝의 접근 — 그래프가 들이고 끝에 되돌린다(`RenderGraph::importResources`)
            uint32                  _elementSize{ 0 };                               ///< 버퍼 원소 바이트(텍스처는 0)
            uint32                  _elementCount{ 0 };                              ///< 원소 수(버퍼 용량, 텍스처는 0)
            RHIBufferSRVIndex       _srv{ kInvalidDescriptorIndex };                 ///< 버퍼의 SRV 번호(버퍼 보기가 읽는 셰이더를 찾는다)
            RHIUnorderedAccessIndex _uav{ kInvalidDescriptorIndex };                 ///< 버퍼의 UAV 번호
            bool                    _bGraphOwned{ false };

            /** @brief 버퍼 등록이면 그 버퍼, 아니면 0 입니다. */
            RHIBufferHandle getBuffer() const { return _viewable == RenderGraphViewableType::Buffer ? RHIBufferHandle{ _handle } : RHIBufferHandle{}; }
            /** @brief 텍스처 등록이면 그 텍스처, 아니면 0 입니다. */
            RHITextureHandle getTexture() const { return _viewable == RenderGraphViewableType::Texture ? RHITextureHandle{ _handle } : RHITextureHandle{}; }
        };

        /** @brief 지난 프레임의 등록을 잊습니다(용량은 남긴다). 프레임 그래프를 돌리기 전에 부른다. */
        void reset();

        /**
         * @brief 구조 버퍼 @p buffer 를 크기(원소 바이트 · 용량)와 함께 이름 @p name 의 칸 @p slot 으로 등록합니다 — 핸들만 받는 판은 없다(버퍼 보기 `RenderBufferInspector` 가 늘 읽을 길이를 안다).
         * @details 거절하고 오류를 남기는 것: 핸들 0, 크기 0(원소 바이트 · 용량), 같은 이름 · 칸을 두 번, 같은 이름의 다른 칸이 다른 처음 접근이나 종류(그래프는 이름마다 상태 하나를 든다).
         *          결과를 돌려주지 않는다 — 거절은 오류 로그가 알리고, 부르는 쪽이 할 일이 없다(등록이 없으면 패스 몸통이 `RenderGraphPassContext::isRegistered` 로 보고 건너뛴다).
         * @param initialAccess 그래프 실행의 시작에 이 버퍼가 있는 상태이자 그래프가 끝에 되돌려 둘 상태입니다(뒤 그래프 · 다음 프레임이 이 상태를 믿는다 — `RenderGraph::importResources`).
         *        그래서 늘 맞다 — 그래프 밖의 다른 사용자(뷰 그래프의 그리기 · 프레임 끝 되읽기)가 바꾸면 쓰고 나서 이 상태로 되돌린다.
         */
        void registerBuffer( const hashed_string& name, uint32 slot, const RHIStructuredBuffer& buffer, RenderGraphAccess initialAccess );
        /** @brief 텍스처 @p texture 를 이름 @p name 의 칸 @p slot 으로 등록합니다. 거절 규칙은 `registerBuffer` 와 같다. */
        void registerTexture( const hashed_string& name, uint32 slot, RHITextureHandle texture, RenderGraphAccess initialAccess );
        /**
         * @brief 그래프가 스스로 추적하는 첨부 @p texture 를 칸 0 으로 등록합니다 — 패스 안 전이(`RenderGraphPassContext::transition`)가 핸들을 찾게 할 뿐, 들이지 않는다.
         * @details 첨부의 시작 · 끝 상태는 그래프의 쓰기 사슬이 정한다 — 들이면 처음 쓰기의 전이가 사라지거나 끝에 되돌려진다.
         */
        void registerAttachment( const hashed_string& name, RHITextureHandle texture );
        /** @brief 그래프가 만든 일시 버퍼 @p buffer 를 칸 0 으로 등록합니다 — 첨부처럼 들이지 않는다(시작 상태는 앞 이름의 끝 상태라 그래프의 첫 사용이 늘 전이를 낸다). */
        void registerGraphBuffer( const hashed_string& name, const RHIStructuredBuffer& buffer );

        /** @brief 이름 @p name 칸 @p slot 의 버퍼입니다. 없으면 0 입니다. */
        RHIBufferHandle findBuffer( const hashed_string& name, uint32 slot ) const
        {
            const Entry* pEntry = findEntry( name, slot, RenderGraphViewableType::Buffer );
            return pEntry != nullptr ? pEntry->getBuffer() : RHIBufferHandle{};
        }
        /** @brief 이름 @p name 칸 @p slot 의 텍스처입니다. 없으면 0 입니다. */
        RHITextureHandle findTexture( const hashed_string& name, uint32 slot ) const
        {
            const Entry* pEntry = findEntry( name, slot, RenderGraphViewableType::Texture );
            return pEntry != nullptr ? pEntry->getTexture() : RHITextureHandle{};
        }
        /** @brief 등록 전부입니다(등록 순서). */
        const vector<Entry>& getEntries() const { return _listEntry; }
        /** @brief 이름마다 처음 등록한 원소의 번호(`getEntries`)입니다. 이름마다 한 번 할 일(그래프에 들이기)이 이것만 돈다. */
        const vector<uint32>& getFirstEntries() const { return _listFirstEntry; }
        /** @brief 이름 @p name 의 칸마다 원소 번호입니다(`getEntries`, 등록하지 않은 칸은 `constant::invalid_index::kUint32`). 등록이 없으면 nullptr 입니다. 레벨 콜백이 이름의 모든 칸을 한 묶음으로 옮긴다. */
        const vector<uint32>* findSlots( const hashed_string& name ) const;
        /** @brief 이름 @p name 칸 @p slot 의 등록입니다. 없으면 nullptr 입니다. */
        const Entry* findEntry( const hashed_string& name, uint32 slot ) const;
        /** @brief 이름 @p name 칸 @p slot 의 등록이 종류 @p viewable 이면 그 등록입니다. 없거나 다른 종류면 nullptr 입니다(조회 한 번으로 핸들 · 뷰 번호를 함께 읽는다). */
        const Entry* findEntry( const hashed_string& name, uint32 slot, RenderGraphViewableType viewable ) const;

    private:
        void registerEntry( const Entry& entry );
        void registerBufferEntry( Entry entry, const RHIStructuredBuffer& buffer );

    private:
        vector<Entry>                                _listEntry;
        vector<uint32>                               _listFirstEntry;
        unordered_map<hashed_string, vector<uint32>> _mapSlotEntry; ///< 이름 → 칸마다 원소 번호. 방출기 수백이 이름 하나를 나눠 써도 찾기가 칸 수와 무관하다. 프레임마다 칸만 비운다(이름은 남긴다)
    };
} // namespace sw
