/**
 * @file EditorDragPayload.h
 * @brief 에디터 끌어 놓기 페이로드(`{종류, id}`)와 받는 쪽의 종류 집합입니다.
 * @details 예전 페이로드는 세 형식(에셋 경로 문자열 · 오브젝트 uint64 · 위젯 타입 이름)이고 받는 쪽이 이름 문자열을 하나씩 비교했다(규칙: `docs/agents/EditorUI.md` 입력 절).
 *          형식을 하나로 두고 받는 쪽이 종류 집합을 넘기면 집합 밖 종류는 어댑터(`Common/Input`)가 거절한다. ImGui 를 쓰지 않는다.
 *          언리얼의 타입 있는 `FDragDropOperation` 과 같은 선이다(기억).
 */
#pragma once
#include "Core/Base/EnumUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"

#include "Editor/Common/EditorSubsystem.h"

namespace sw::editor
{
    /** @brief 끌어 놓기로 옮기는 것의 종류입니다. */
    enum class EditorPayloadKind : uint8
    {
        Asset = 0,  ///< 에셋(id 는 에셋 id)
        GameObject, ///< 씬 오브젝트(id 는 게임 오브젝트 id)
        WidgetType, ///< UI 위젯 타입(id 는 타입 번호)
        Count
    };
    static_assert( static_cast<uint32>( EditorPayloadKind::Count ) <= 32, "EditorPayloadKindSet 은 uint32 비트 하나에 종류 하나를 담는다" );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @struct EditorDragPayload
     * @brief 끄는 것 하나입니다. 문자열 · 포인터를 담지 않는 POD 라 ImGui 페이로드 버퍼에 그대로 복사된다.
     */
    struct EditorDragPayload
    {
        EditorPayloadKind _kind{ EditorPayloadKind::Asset };
        uint64            _id{ 0 };

        // 페이로드 이름 표(종류마다 id → 이름). 끌기는 문자열 대신 id 를 싣고 받는 쪽이 이 표로 이름을 되찾는다. ImGui 가 없어 Model(명령)도 대상 id 를 푼다.
        /** @brief 이름(에셋 id · 위젯 타입 이름)을 페이로드 id 로 바꿉니다. 같은 이름은 같은 id 이고 `findName` 으로 되돌린다. */
        SW_EDITOR_API static uint64 registerName( EditorPayloadKind kind, string_view name );
        /** @brief `registerName` 이 만든 id 의 이름입니다. 모르는 id 면 false 입니다. */
        [[nodiscard]] SW_EDITOR_API static bool findName( EditorPayloadKind kind, uint64 id, string& outName );
        /** @brief 에셋 id 를 에셋 페이로드 id 로 올립니다. 디스크 경로(절대)를 넘기면 멈춘다(한 에셋은 한 id). */
        SW_EDITOR_API static uint64 registerAssetID( string_view assetID );
        /** @brief 에셋 페이로드 id 의 에셋 id 입니다. 디스크 자리가 필요한 쪽은 받은 에셋 id 를 `AssetPaths::findLooseFile` 로 푼다. */
        [[nodiscard]] SW_EDITOR_API static bool findAssetID( uint64 id, string& outAssetID );
        /**
         * @brief `findAssetID` 와 같되 글을 복사하지 않고 표 안의 글을 가리킵니다(놓을 자리가 끌기 중 프레임마다 거르는 길). 모르는 id 면 빈 값입니다.
         * @details 돌려준 글은 다음 `registerName` 까지만 유효하다(한도를 넘으면 표를 비운다). 받은 자리에서 바로 쓰고 담아 두지 않는다.
         */
        [[nodiscard]] SW_EDITOR_API static optional<string_view> findAssetIDView( uint64 id );
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @class EditorDragPayloadSubsystem
     * @brief 페이로드 이름 표(종류마다 id → 이름)의 주인입니다. 쓰는 쪽은 `EditorDragPayload` 의 정적 함수다.
     */
    class EditorDragPayloadSubsystem final : public EditorSubsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "EditorDragPayloadSubsystem" );
        void resetToFreshEditor() override { _arrMapName = NameTable{}; }

        unordered_map<uint64, string>& getNames( EditorPayloadKind kind ) { return _arrMapName[kind]; }

    private:
        using NameTable = EnumArray<EditorPayloadKind, unordered_map<uint64, string>>;

        NameTable _arrMapName{};
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @struct EditorPayloadKindSet
     * @brief 받는 쪽이 받을 페이로드 종류의 집합입니다. 집합 밖 종류는 놓을 자리로 보이지도 않는다.
     */
    struct EditorPayloadKindSet
    {
        uint32 _bits{ 0 };

        constexpr EditorPayloadKindSet() = default;
        constexpr EditorPayloadKindSet( std::initializer_list<EditorPayloadKind> listKind )
        {
            for ( const EditorPayloadKind kind : listKind )
            {
                _bits |= makeBit( kind );
            }
        }
        /** @brief @p kind 를 받으면 true 입니다. */
        constexpr bool contains( EditorPayloadKind kind ) const { return ( _bits & makeBit( kind ) ) != 0; }
        /** @brief 받는 종류가 하나도 없으면 true 입니다. */
        constexpr bool isEmpty() const { return _bits == 0; }

    private:
        static constexpr uint32 makeBit( EditorPayloadKind kind ) { return EnumUtil::bit<uint32>( kind ); }
    };
} // namespace sw::editor
