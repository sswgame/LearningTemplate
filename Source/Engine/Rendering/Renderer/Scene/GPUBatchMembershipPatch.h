/**
 * @file GPUBatchMembershipPatch.h
 * @brief 그리는 차례 목록(`GPUInstanceOrder`)과, 배치 순서를 그대로 두고 배치의 구성원만 바꾸는 한 빌드의 변경(빠지는 칸 · 들어오는 칸)을 그 목록 · 배치 구간에 반영하는 규칙입니다.
 * @details 빌더(`GPUSceneBuilder::patchBatchMembership`)가 후보가 배치에 드나들기만 한 빌드에서 쓴다 — 다시 나누기(정렬)와 전체 방출 없이
 *          배치마다 남은 구성원과 들어온 구성원을 칸 순으로 섞는다(언리얼 FScene 의 프리미티브 더하기 · 빼기, 유니티 GPU Resident Drawer 의 배치 인스턴스 목록).
 *          배치 번호가 그대로라 칸 순 인스턴스 배열의 다른 칸(배치 번호)은 바뀌지 않는다(배치가 생기거나 비면 빌더가 이어서 `reorderOpaqueBatches` 로 배치를 줄 세운다). 씬 · 머티리얼을 모르는 규칙만 따로 두어 단위 테스트가 직접 본다.
 */
#pragma once
#include "Core/Container/vector.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @class GPUInstanceOrder
     * @brief 그리는 차례 → GPUScene 칸 목록과, 지난 발행(`takeChanges`) 뒤 값이 바뀐 차례 구간입니다.
     * @details 목록을 고치는 길이 이 형식의 함수뿐이라 바뀐 구간을 적지 않고는 고칠 수 없다. 렌더 스레드는 구간만 올리고 목록 전체를 견주지 않는다
     *          (언리얼 GPUScene 이 바뀐 원소를 적어 두고 그것만 올리는 것과 같은 자리다).
     */
    class SW_API GPUInstanceOrder
    {
    public:
        /** @brief 지금 차례 → 칸 목록입니다. */
        const vector<uint32>& getSlots() const { return _listSlot; }
        /** @brief 차례 수입니다. */
        uint32 getCount() const { return static_cast<uint32>( _listSlot.size() ); }
        /** @brief 용량만 늘립니다. */
        void reserve( size_t count ) { _listSlot.reserve( count ); }
        /** @brief 모두 비웁니다(전체 다시 나누기). 뒤에 붙이는 것은 모두 바뀐 차례다. */
        void clear() { truncate( 0u ); }
        /** @brief 앞 @p count 개만 남깁니다(투명 꼬리를 다시 놓기 앞). 이 자리 뒤에 다시 붙이는 것은 모두 바뀐 것으로 봅니다. */
        void truncate( uint32 count );
        /** @brief 끝에 칸 @p slot 을 붙입니다. */
        void append( uint32 slot );
        /**
         * @brief 목록을 @p inoutListSlot 과 맞바꿉니다(옛 목록이 거기 남는다).
         * @param listChanged 새 목록에서 옛 목록과 값이 다를 수 있는 차례 구간입니다. 옛 길이 밖 차례는 여기 들어 있어야 한다.
         */
        void replace( vector<uint32>& inoutListSlot, const vector<GPUInstanceDirtyRange>& listChanged );
        /** @brief 지난 `takeChanges` 뒤에 목록이 바뀌었으면 true 입니다. */
        [[nodiscard]] bool isChanged() const { return _changedFrom != kUnchanged || _listChanged.empty() == false; }
        /** @brief 바뀐 구간을 시작 순 · 겹침 없이 @p outListRange 에 담고 표시를 비웁니다. */
        void takeChanges( vector<GPUInstanceDirtyRange>& outListRange );

    private:
        static constexpr uint32 kUnchanged = constant::InvalidIndex::kUint32;

        vector<uint32>                _listSlot;
        vector<GPUInstanceDirtyRange> _listChanged;               ///< 정렬 · 합치기 전의 바뀐 구간
        uint32                        _changedFrom{ kUnchanged }; ///< 이 차례부터 끝까지 바뀌었다(자르고 다시 붙인 꼬리)
    };

    /**
     * @enum GPUBatchMemberFlag
     * @brief 한 빌드에서 칸 하나가 배치에서 빠지는지 · 들어가는지의 비트입니다(`GPUBatchMembershipPatch`).
     */
    ENUM( Flags )
    enum class GPUBatchMemberFlag : uint8
    {
        None  = 0,
        Leave = 1u << 0, ///< 지난 차례에서 빠진다(지움 · 숨김 · 키 바뀜)
        Enter = 1u << 1, ///< 배치에 들어간다(더함 · 보임 · 키 바뀜)
    };

    /**
     * @class GPUBatchMembershipPatch
     * @brief 한 빌드에서 배치에 들어가고 빠지는 칸입니다. `reset` 으로 칸 수를 정하고 `markLeave` · `addEnter` 로 채운 뒤 `rewriteOrder` 로 차례에 반영합니다.
     * @details 키가 바뀐 칸은 빠짐(옛 배치)과 들어옴(새 배치)이 둘 다다.
     */
    class SW_API GPUBatchMembershipPatch
    {
    public:
        /** @brief 배치 @p _batchIndex 에 들어가거나 거기서 빠지는 칸 @p _slot 입니다. */
        struct MemberEntry
        {
            uint32 _batchIndex{ 0 };
            uint32 _slot{ 0 };
        };

        /** @brief 칸 @p slotCount 개의 빈 변경으로 되돌립니다. */
        void reset( uint32 slotCount );
        /** @brief 칸 @p slot 이 지난 차례의 배치 @p batchIndex 에서 빠집니다. */
        void markLeave( uint32 batchIndex, uint32 slot );
        /** @brief 칸 @p slot 이 배치 @p batchIndex 에 들어갑니다. */
        void addEnter( uint32 batchIndex, uint32 slot );
        /** @brief 투명 칸 @p slot 이 드나든다고 표시만 합니다. 투명 꼬리는 깊이 순이라 부른 쪽이 다시 붙이므로 `rewriteOrder` 는 이 칸을 보지 않습니다. */
        void markTransparent( uint32 slot, GPUBatchMemberFlag flag );
        /** @brief 칸마다의 표시(`GPUBatchMemberFlag`)입니다. 칸 수만큼입니다. */
        const vector<GPUBatchMemberFlag>& getFlags() const { return _listFlag; }
        /** @brief 들어오는 칸입니다(`rewriteOrder` 뒤에는 배치 번호 오름차순). */
        const vector<MemberEntry>& getEntries() const { return _listEnter; }

        /**
         * @brief 배치 @p pBatch[0, @p batchCount) 의 차례를 다시 씁니다. 배치마다 지난 차례에서 빠지는 칸을 빼고, 들어오는 칸을 칸 순 자리에 넣습니다(지난 차례가 칸 순이면 결과도 칸 순 — 다시 나누기와 같은 차례다).
         * @details 드나드는 칸의 자리만 이진 탐색하고 그 사이는 통째로 복사한다 — 구성원이 드나드는 배치의 지난 구간은 칸 순이어야 한다(한 배치는 키가 같은 후보의 연속이라 그렇다).
         *          배치의 `_instanceBase` · `_instanceCount` · `_visibleBase` · `_visibleCapacity` 를 새 차례로 고친다. LOD 단계 배치(인스턴스가 없고 단계 수가 0)는 인스턴스 구간이 비고
         *          가시 구간은 바로 앞 머리 배치만큼이다(`GPUSceneBuilder::appendBatchGroup`). 드나드는 칸의 배치 번호는 @p batchCount 보다 작아야 한다.
         *          [@p freshBatchBegin, @p batchCount) 는 이번에 끝에 새로 붙인 배치다 — 지난 구성원이 없고 LOD 단계 배치로 보지 않는다(들어오는 칸만 받는다).
         * @param freshBatchBegin 새로 붙인 첫 배치 번호입니다. 새 배치가 없으면 @p batchCount 입니다.
         * @param inoutOrder       지난 차례 → 칸을 새 차례로 바꿉니다. 새 목록은 배치 @p batchCount 개의 구간만 담는다(투명 꼬리는 부른 쪽이 다시 붙인다).
         *                      값이 달라진 차례만 바뀐 구간으로 적는다 — 빠진 수와 들어온 수가 맞아 밀림이 0 으로 돌아온 뒤는 적지 않는다.
         */
        void rewriteOrder( GPUMeshBatch* pBatch, uint32 batchCount, uint32 freshBatchBegin, GPUInstanceOrder& inoutOrder );

    private:
        vector<GPUBatchMemberFlag> _listFlag;
        vector<MemberEntry>        _listEnter;
        vector<MemberEntry>        _listLeave;
        vector<uint32>             _listTransparentSlot; ///< `markTransparent` 가 표시한 칸(다음 `reset` 이 표시를 되돌린다)
        /// @brief `rewriteOrder` 가 새 차례를 짓는 작업 배열과 바뀐 구간입니다(프레임마다 할당하지 않는다).
        vector<uint32>                _listScratchOrder;
        vector<GPUInstanceDirtyRange> _listScratchChanged;
    };
} // namespace sw
