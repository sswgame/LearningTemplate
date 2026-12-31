/**
 * @file EditSnapshotHistory.h
 * @brief 문서 상태의 되돌리기와 저장한 값 한 벌입니다. 편집 모델은 편집 직전 스냅샷을, 글 문서는 바뀐 가운데 글만 명령 스택(`CommandStack`)의 명령 하나로 올립니다(ImGui 없음).
 * @details 공용 스택을 통해 Ctrl+Z · History 창 · 메모리 한도 · 열린 상호작용 검사가 같은 이력을 사용한다. 끄는 구간(슬라이더 끌기)의 편집은 한 명령이다.
 *          지금 기록은 만들 때 받은 `CommandStack`(문서 패널의 스택)이다. 주인은 지금 상태를 만들고(`capture`) 넣는(`apply`) 법만 준다.
 *          구간 쥐기 · 미저장 판정 · 편집 단계 번호는 `UndoRecorder` 하나가 갖는다. 이 형식은 단계가 쥘 값만 정한다.
 *          언리얼 트랜잭션 버퍼 · 유니티 Undo 는 프로세스에 하나, Godot `EditorUndoRedoManager` 는 문서(씬 · 리소스)마다 history 를 둔다 — 문서 스택에 묶는 Godot 쪽을 따른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

#include "Editor/Base/Workspace/Undo/UndoRecorder.h"

#include "Foundation/Reflection/HasStaticType.h"

namespace sw::editor
{
    /**
     * @struct EditSnapshotBytes
     * @brief 되돌리기 단계의 스냅샷 값이 쥔 바이트입니다(되돌리기 바이트 한도가 센다). 셀 수 없는 형식은 컴파일이 거절한다.
     * @details 글은 길이, 수 · 열거는 크기, 반사 타입은 바이너리 직렬화 크기, 시퀀스는 원소 합이다. 그 밖의 스냅샷은 모델이 자기 직렬화로 센다(`EditSnapshotHistory::bindMeasured`).
     *          `sizeof` 로 세면 벡터 · 맵을 든 스냅샷이 24 바이트로 세어져 큰 문서의 단계가 한도에 닿지 않는다. 런타임 형식에는 에디터 셈을 두지 않는다.
     */
    struct SW_EDITOR_API EditSnapshotBytes
    {

        /** @brief @p T 를 이 형식이 셀 수 있으면 true 입니다. */
        template <typename T>
        static constexpr bool isMeasurable()
        {
            constexpr bool bPlainValue = std::is_same_v<T, string> || std::is_arithmetic_v<T> || std::is_enum_v<T>;
            if constexpr ( bPlainValue || HasStaticType_v<T> )
                return true;
            else if constexpr ( IsRange<T>::value )
                return isMeasurable<typename T::value_type>();
            else
                return false;
        }

        template <typename T>
        static uint64 measure( const T& value )
        {
            if constexpr ( std::is_same_v<T, string> )
            {
                return static_cast<uint64>( value.size() );
            }
            else if constexpr ( std::is_arithmetic_v<T> || std::is_enum_v<T> )
            {
                return static_cast<uint64>( sizeof( T ) );
            }
            else if constexpr ( HasStaticType_v<T> )
            {
                return measureReflected( *T::StaticType(), &value );
            }
            else if constexpr ( IsRange<T>::value )
            {
                uint64 bytes = 0;
                for ( const auto& element : value )
                {
                    bytes += measure( element );
                }
                return bytes;
            }
            else
            {
                static_assert( sizeof( T ) == 0, "a snapshot type must be a string, a number, a reflected type or a sequence of those - bind others with bindMeasured" );
                return 0;
            }
        }

    private:
        /** @brief 반사 타입 @p type 의 값 @p pInstance 의 바이너리 직렬화 크기입니다. 직렬화가 실패하면 그 오류를 남기고 0 입니다. */
        static uint64 measureReflected( const TypeInfo& type, const void* pInstance );

    private:
        template <typename T, typename = void>
        struct IsRange : std::false_type
        {
        };
        template <typename T>
        struct IsRange<T, std::void_t<typename T::value_type, decltype( std::declval<const T&>().begin() ), decltype( std::declval<const T&>().end() )>> : std::true_type
        {
        };
    };

    /**
     * @struct EditTextChange
     * @brief 두 글의 공통 접두 · 접미를 뺀 변경 구간입니다. 글 문서의 단계가 문서 전체 글 두 벌을 쥐지 않게 한다(타일맵 · 그래프 문서는 MB 단위다, 감사 E-13 바이트 한도).
     */
    struct SW_EDITOR_API EditTextChange
    {
        string _removed{};
        string _added{};
        uint32 _prefixLength{ 0 };
        uint32 _suffixLength{ 0 };

        /** @brief 편집 전후 글의 공통 접두 · 접미를 빼고 바뀐 가운데 부분만 남깁니다. */
        static EditTextChange make( string_view before, string_view after );
        /** @brief 지금 글 @p currentText 의 가운데를 @p middle 로 바꾼 글입니다. 앞 · 뒤 길이가 안 맞으면 지금 글 그대로다. */
        string rebuild( string_view currentText, string_view middle ) const;
    };

    /**
     * @class EditSnapshotHistory
     * @brief 상태 값 @p TSnapshot 의 되돌리기와 저장한 값입니다. 새 문서를 읽으면(`reset`) 둘이 같이 바뀌어 옛 문서의 기록이 남지 않습니다.
     * @details 전 값을 잡는 법이 둘이고, 주인은 생성자에서 하나만 묶는다(둘 다 부르면 단언).
     *          - 스냅샷(`bind`): 창구의 `edit` 이 고치기 앞에서 전 값을 잡는다. 명령은 전 값만 들고, 처음 되돌릴 때 그때의 상태를 다시 하기 값으로 잡는다(스택 차례상 그때가 편집 직후다).
     *            값을 통째로 드는 까닭은 기록 없이 글을 바꾸는 길(`CatalogDocument::applyText`) 뒤에도 그 단계의 상태로 정확히 돌아가야 하기 때문이다.
     *          - 기준 글(`bindBaseline`): 고친 뒤에 알리는 글 문서다. 마지막으로 기록한 글을 늘 들고 있다가 바뀐 가운데(`EditTextChange`)만 단계로 올린다. 대상(`selectSource`)을 갈아 끼울 수 있다.
     *          편집을 알림으로만 내는 모델(`AudioEventEditModel` · `InputMapViewModel` · `DataTableViewModel`)은 이 형식을 들지 않는다. 문서 패널이 문서 글로 든다(프레임마다 표를 직렬화하지 않는다).
     * @tparam TSnapshot 되돌리기 한 단계의 값입니다. 글로 담는 상태는 `string` 이다.
     * @tparam TSaved 저장한 값의 형식입니다(저장한 값으로 되돌리기 · 비동기 저장이 쓴다). 글이 정본인 문서는 `string`(기본)입니다.
     */
    template <typename TSnapshot, typename TSaved = string>
    class EditSnapshotHistory final
    {
    public:
        /**
         * @struct Source
         * @brief 되돌리기 대상 하나입니다. 단계가 함께 쥐므로 다른 대상을 고른 뒤 되돌려도 그 편집이 있던 대상으로 돌아간다. 대상이 사라지면 기록을 비운다(`clearSource`).
         */
        struct Source
        {
            Delegate<TSnapshot()>                _capture{}; ///< 지금 상태를 만든다
            Delegate<bool( const TSnapshot& )>   _apply{};   ///< 되돌린 상태를 넣는다(넣은 뒤 주인이 할 일까지). 읽지 못하면 대상을 그대로 두고 false — 스택이 위치를 옮기지 않는다(`CommandStack::undo`)
            Delegate<uint64( const TSnapshot& )> _measure{}; ///< 스냅샷 하나의 바이트(`bindMeasured` 만)
        };

        /** @brief 명령을 @p stack(문서 패널의 스택, 테스트는 자기 스택)에 올리고 저장한 값을 @p saved 로 둡니다. 스택은 이 기록보다 오래 산다. */
        explicit EditSnapshotHistory( CommandStack& stack, TSaved saved = TSaved{} )
            : _recorder{ stack }
            , _pSource{}
            , _before{}
            , _saved{ std::move( saved ) }
        {
        }
        EditSnapshotHistory( const EditSnapshotHistory& )            = delete;
        EditSnapshotHistory& operator=( const EditSnapshotHistory& ) = delete;

        /**
         * @brief 지금 상태를 만드는 법(@p capture)과 되돌린 상태를 넣는 법(@p apply)입니다(`Source`). 모델의 생성자에서 한 번 겁니다.
         * @param readInteraction 편집 창구(`getEditRecorder`)가 끄는 구간을 쥘지 정할 때 읽습니다(`UndoRecorder::bindEdit`). 묶지 않으면 편집마다 한 단계다.
         */
        void bind( Delegate<TSnapshot()> capture, Delegate<bool( const TSnapshot& )> apply, UndoRecorder::InteractionDelegate readInteraction = {} )
        {
            static_assert( EditSnapshotBytes::isMeasurable<TSnapshot>(), "EditSnapshotBytes cannot measure this snapshot type - use bindMeasured" );
            bindSnapshot( Source{ std::move( capture ), std::move( apply ), {} }, std::move( readInteraction ) );
        }
        /**
         * @brief `EditSnapshotBytes` 가 셀 수 없는 스냅샷(반사가 아닌 런타임 형식)의 `bind` 입니다. @p measure 는 스냅샷 하나의 바이트이며, 모델이 자기 파일 직렬화의 크기로 센다.
         * @details 셈을 런타임 형식에 두면 에디터만 쓰는 손 셈이 게임 헤더에 남는다. 직렬화는 모델이 이미 가진 길이라 빠진 칸이 없다.
         */
        void bindMeasured( Delegate<TSnapshot()> capture, Delegate<bool( const TSnapshot& )> apply, Delegate<uint64( const TSnapshot& )> measure, UndoRecorder::InteractionDelegate readInteraction = {} )
        {
            static_assert( EditSnapshotBytes::isMeasurable<TSnapshot>() == false, "EditSnapshotBytes measures this snapshot type - use bind" );
            bindSnapshot( Source{ std::move( capture ), std::move( apply ), std::move( measure ) }, std::move( readInteraction ) );
        }
        /**
         * @brief 고친 뒤에 알리는 글 문서로 씁니다. 주인의 생성자에서 한 번 걸고, 대상은 `selectSource` 로 준다. 대상이 없는 동안의 알림은 기록하지 않는다.
         * @details 글은 끄는 구간의 끝에 한 번만 만든다. 구간 동안 만들면 끄는 프레임마다 문서 전체를 직렬화한다.
         */
        void bindBaseline( UndoRecorder::InteractionDelegate readInteraction )
        {
            static_assert( std::is_same_v<TSnapshot, string>, "only text states keep a baseline - use bind" );
            SW_ASSERT( readInteraction.isBound() );
            _recorder.bindEdit( {}, SW_DELEGATE_LAMBDA( Delegate<void( string_view )>, [this]( string_view label )
            {
                if ( _pSource == nullptr )
                    return;
                string after = _pSource->_capture();
                recordEdit( _before, after, label );
                _before = std::move( after ); // 끝 글이 다음 편집의 전 글이다
            } ),
                                std::move( readInteraction ) );
        }

        // --- 기준 글 문서(`bindBaseline`) -----------------------------------------------------------------------------

        /** @brief 편집할 대상을 @p source 로 바꿉니다. 쥔 편집이 있으면 먼저 앞 대상의 단계로 올리고, 새 대상의 지금 글이 기준이 된다. 묶지 않은 @p source 는 기록할 글이 없는 대상이다. */
        void selectSource( Source source )
        {
            SW_ASSERT( source._capture.isBound() == source._apply.isBound() );
            _recorder.commitHeld();
            _pSource = source._capture.isBound() ? make_shared<const Source>( std::move( source ) ) : shared_ptr<const Source>{};
            resetBaseline();
        }
        /** @brief 지금 대상을 기록 밖에서 고쳤거나(파일로 되돌리기 · 다시 읽기 · 되돌리기 단계) 대상을 새로 읽었습니다. 기준 글을 다시 잡고 쥔 구간을 버린다. */
        void resetBaseline() { resetBaseline( _pSource != nullptr ? _pSource->_capture() : TSnapshot{} ); }
        /** @brief 지금 대상의 글 @p baseline 을 이미 만들어 둔 쪽(워커의 미리 읽기)이 부릅니다. 큰 문서의 글을 게임 스레드가 다시 만들지 않는다. */
        void resetBaseline( TSnapshot baseline )
        {
            _before = std::move( baseline );
            _recorder.dropHeld();
        }
        /** @brief 기준 글이 디스크의 글입니다(읽은 직후 · 저장 직후). 지금 단계가 저장 지점이 된다. */
        void markBaselineSaved()
        {
            static_assert( std::is_same_v<TSnapshot, TSaved>, "the baseline is saved as it is - use markSaved" );
            markSaved( _before );
        }
        /** @brief 이미 적용한 편집(@p before → @p after)을 지금 대상의 한 단계로 올립니다. 글이 같으면 올리지 않는다. 알림을 거치지 않고 글을 바꾼 길(자동 저장 사본 복원)도 쓴다. */
        void recordEdit( string_view before, string_view after, string_view label )
        {
            static_assert( std::is_same_v<TSnapshot, string>, "only text states record a text change" );
            if ( _pSource == nullptr || before == after )
                return;
            // 단계는 스택 차례로만 실행되므로 되돌릴 때 대상의 지금 글은 이 편집 뒤의 글이다. 두 단계가 한 상태를 함께 쥔다.
            struct TextStep
            {
                shared_ptr<const Source> _pSource;
                EditTextChange           _change;
            };
            const shared_ptr<const TextStep> pStep = make_shared<const TextStep>( TextStep{ _pSource, EditTextChange::make( before, after ) } );
            const uint64                     held  = static_cast<uint64>( pStep->_change._removed.size() + pStep->_change._added.size() );
            _recorder.push( label, SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, pStep]()
            { return applyText( *pStep->_pSource, pStep->_change, pStep->_change._removed ); } ),
                            SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, pStep]()
            { return applyText( *pStep->_pSource, pStep->_change, pStep->_change._added ); } ),
                            held );
        }
        /** @brief 이 기록이 올린 단계를 스택에서 모두 빼고 대상을 놓습니다(같은 스택의 다른 단계는 남는다). */
        void clearSource()
        {
            _pSource.reset();
            _before = TSnapshot{};
            _recorder.clear();
        }

        // --- 편집 창구 · 끄는 구간(`UndoRecorder`) ----------------------------------------------------------------------

        /** @brief 명령이 올라가는 스택입니다. Ctrl+Z · 되돌리기 단추가 이 스택을 움직인다. */
        CommandStack& getStack() const { return _recorder.getStack(); }
        /** @brief Model 의 편집 함수가 쓰는 창구입니다. 스냅샷 모델은 `edit` 만, 기준 글 문서는 `notifyEdited` 도 쓴다. */
        const DocumentEditRecorder& getEditRecorder() const { return _recorder.getEditRecorder(); }
        /** @brief 쥔 끄는 구간이 있고 위젯 · 기즈모를 놓았으면 한 단계로 올립니다. 패널이 그리기마다 부른다. */
        void flush() { _recorder.flush(); }
        /** @brief 끄는 구간을 쥐고 있으면 true 입니다. 쥔 편집은 문서를 이미 바꿨으므로 미저장이다. */
        [[nodiscard]] bool isHolding() const { return _recorder.isHolding(); }

        // --- 저장한 값 · 저장 지점 --------------------------------------------------------------------------------------

        /**
         * @brief 문서를 새로 읽었습니다. 저장한 값이 @p saved 이고 이 문서의 되돌리기 기록을 비우며, 지금이 저장 지점이다.
         * @details 저장 지점은 스택이 아니라 이 문서의 편집 단계 번호다(`getEditStep`). 스택을 같이 쓰는 다른 문서(같은 창의 다른 파일)의 미저장은 그대로다.
         */
        void reset( TSaved saved )
        {
            _recorder.clear();
            markSaved( std::move( saved ) );
        }
        /** @brief 저장에 성공했습니다. 되돌리기 기록은 남습니다(저장 뒤에도 되돌릴 수 있다). 이 문서의 지금 단계가 저장 지점이 된다. */
        void markSaved( TSaved saved ) { markSavedAt( std::move( saved ), getEditStep() ); }
        /** @brief 비동기 저장이 끝났습니다. 맡길 때의 값 @p saved 와 단계 @p editStep(`getEditStep`)이 저장 지점이다(그 사이 편집은 미저장으로 남는다). */
        void markSavedAt( TSaved saved, uint64 editStep )
        {
            _saved = std::move( saved );
            _recorder.markSavedAt( editStep );
        }
        const TSaved& getSaved() const { return _saved; }
        /** @brief 이 기록의 편집 단계 번호입니다(`UndoRecorder::getEditStep` — 저장 지점은 스택이 아니라 기록마다 둔다). */
        uint64 getEditStep() const { return _recorder.getEditStep(); }
        /** @brief 기록 없이 문서를 바꿨습니다(`UndoRecorder::markUnsaved`). */
        void               markUnsaved() { _recorder.markUnsaved(); }
        [[nodiscard]] bool isUnsaved() const { return _recorder.isUnsaved(); }

    private:
        /** @brief 스냅샷 모델의 단계 하나가 쥔 값입니다. */
        struct Step
        {
            TSnapshot _before;
            TSnapshot _after;
            bool      _bHasAfter; // NOLINT(sw-bool-flag): 집합체다(중괄호로 만든다)
        };

        void bindSnapshot( Source source, UndoRecorder::InteractionDelegate readInteraction )
        {
            SW_ASSERT( source._capture.isBound() && source._apply.isBound() );
            _pSource = make_shared<const Source>( std::move( source ) );
            _recorder.bindEdit( SW_DELEGATE_LAMBDA( Delegate<void()>, [this]()
            { _before = _pSource->_capture(); } ),
                                SW_DELEGATE_LAMBDA( Delegate<void( string_view )>, [this]( string_view label )
            {
                pushStep( std::move( _before ), label );
                _before = TSnapshot{}; // 옮긴 뒤 상태는 형식마다 달라 빈 값으로 맞춘다
            } ),
                                std::move( readInteraction ) );
        }

        /** @brief 편집 직전 상태 @p before 를 명령으로 올립니다. 다시 하기 기록은 스택이 버린다. 전 값은 단계로 옮겨 단계마다 문서를 한 벌 더 복사하지 않는다. */
        void pushStep( TSnapshot&& before, string_view label )
        {
            const uint64           bytes = measureHeldBytes( before );
            const shared_ptr<Step> pStep = make_shared<Step>( Step{ std::move( before ), TSnapshot{}, false } );
            // 편집 단계 번호는 기록기가 적용한 뒤에 옮긴다(`UndoRecorder::push`)
            _recorder.push( label, SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, pStep]()
            {
                if ( pStep->_bHasAfter == false )
                {
                    pStep->_after     = _pSource->_capture(); // 처음 되돌릴 때의 상태가 편집 직후다(스택 차례)
                    pStep->_bHasAfter = true;
                }
                return _pSource->_apply( pStep->_before );
            } ),
                            SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, pStep]()
            { return _pSource->_apply( pStep->_after ); } ),
                            bytes * 2 );
        }

        /** @brief 대상 @p source 의 지금 글에서 @p change 의 가운데를 @p middle 로 바꿔 넣습니다. 넣은 뒤의 글이 다음 편집의 전 글이다. */
        [[nodiscard]] bool applyText( const Source& source, const EditTextChange& change, const string& middle )
        {
            const bool bApplied = source._apply( change.rebuild( source._capture(), middle ) );
            resetBaseline();
            return bApplied;
        }

        /** @brief 단계가 쥔 바이트입니다(`EditSnapshotBytes`, 셀 수 없는 형식은 `bindMeasured` 로 받은 셈). */
        uint64 measureHeldBytes( const TSnapshot& snapshot ) const
        {
            if constexpr ( EditSnapshotBytes::isMeasurable<TSnapshot>() )
                return EditSnapshotBytes::measure( snapshot );
            else
                return _pSource->_measure( snapshot ); // `bind` 가 컴파일에서 거절하므로 `bindMeasured` 로만 묶였다
        }

    private:
        UndoRecorder             _recorder;
        shared_ptr<const Source> _pSource; ///< 지금 대상. 기준 글 문서는 고르기 전 · 비운 뒤 · 글이 없는 대상일 때 없다
        TSnapshot                _before;  ///< 다음 단계의 전 값. 스냅샷 모델은 창구가 고치기 앞에서 잡고(쥔 구간이면 구간 첫 편집의 것), 글 문서는 마지막으로 기록한 글이다
        TSaved                   _saved;
    };
} // namespace sw::editor
