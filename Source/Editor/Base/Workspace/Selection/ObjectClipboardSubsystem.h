/**
 * @file ObjectClipboardSubsystem.h
 * @brief 복사한 GameObject 와 컴포넌트의 직렬화 상태를 담는 버퍼입니다(복사 · 붙여 넣기).
 * @details 편집기 범위의 서브시스템이고, 인스턴스가 내려갈 때 호스트의 맡김 칸(`IModuleStateTable`)에 맡겨 리로드 · 백엔드 교체 뒤에도 복사한 내용이 남는다.
 *          언리얼은 액터 복사를 텍스트로 내보내 OS 클립보드에 두고(`edactCopySelected` → `FPlatformApplicationMisc::ClipboardCopy`),
 *          유니티는 에디터 프로세스의 내부 붙여 넣기 버퍼에 둔다. 여기는 후자다 — 바이너리 상태라 OS 클립보드에 올리지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Base/EditorSubsystem.h"

namespace sw
{
    class Component;
} // namespace sw

namespace sw::editor
{
    /**
     * @class ObjectClipboardSubsystem
     * @brief 오브젝트 · 컴포넌트 복사 버퍼입니다(편집기 범위). 게임 스레드에서만 씁니다.
     * @details 붙여 넣기의 로직은 `EditorSceneCommands` · `EditorTransformCommands` 에 있고 여기는 값만 든다. 리로드 너머로 맡기는 것은 오브젝트뿐이다 — 컴포넌트 형식은 리로드로 바뀔 수 있다.
     */
    class SW_EDITOR_API ObjectClipboardSubsystem final : public EditorSubsystem
    {
    public:
        /**
         * @struct Entry
         * @brief 복사한 오브젝트 하나입니다. 서브트리는 부모부터 차례로 담긴다.
         */
        struct Entry
        {
            hashed_string _name;
            uint64        _savedID{ 0 };          ///< 복사한 때의 오브젝트 id(붙여 넣을 때 사본끼리 잇는 열쇠)
            vector<uint8> _stateBytes;            ///< `ObjectStateSerializer::save` 결과
            string        _prefabPath;            ///< 프리팹 인스턴스였으면 그 경로
            uint64        _prefabSourceHash{ 0 }; ///< 복사한 인스턴스가 나온 프리팹의 판. 사본도 그 판에서 나온 내용이다
            string        _prefabOverrideXML;     ///< 원본이 읽은 덮어쓰기 — 사본도 대상 없는 항목을 남긴다(유니티의 복제)
            bool          _bRoot{ SW_FALSE };     ///< 복사한 루트(붙여 넣을 때 씬의 루트로 둔다)
        };

        SW_SUBSYSTEM_NAME( "ObjectClipboardSubsystem", MemoryTag::Editor );
        void resetToFreshEditor() override { clear(); }
        /** @brief 앞선 인스턴스가 맡긴 버퍼를 되찾습니다. */
        SubsystemInitResult initializeSubsystem() override;
        /** @brief 다음 인스턴스를 위해 버퍼를 맡깁니다. */
        void shutdownSubsystem() override;

        /** @brief 버퍼를 @p listEntry 로 바꿉니다. */
        void setEntries( vector<Entry>&& listEntry ) { _listEntry = std::move( listEntry ); }
        /** @brief 지금 담긴 오브젝트들입니다. 비어 있으면 복사한 것이 없습니다. */
        [[nodiscard]] const vector<Entry>& getEntries() const { return _listEntry; }

        /** @brief 컴포넌트 @p pComp 의 값을 복사합니다. nullptr 이거나 형식 정보가 없으면 앞 내용을 그대로 둡니다. */
        void copyComponent( const Component* pComp );
        /** @brief 복사한 컴포넌트가 있으면 true 입니다. */
        bool          hasCopiedComponent() const { return _copiedComponentXML.empty() == false; }
        const string& getCopiedComponentTypeName() const { return _copiedComponentTypeName; }
        /** @brief 복사한 컴포넌트의 값입니다(XML — 프리셋 파일과 같은 형식 하나). 붙여 넣기는 `EditorTransformCommands::pasteCopiedComponentValues` 가 합니다. */
        const string& getCopiedComponentXML() const { return _copiedComponentXML; }

    private:
        /** @brief 버퍼를 비웁니다. */
        void clear();

    private:
        vector<Entry> _listEntry;
        string        _copiedComponentXML;
        string        _copiedComponentTypeName;
    };
} // namespace sw::editor
