#include "pch.h"

#include "Editor/Common/Backend/Model/Platform/WindowsFileDialog.h"

#include "Core/Base/PlatformOSHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Backend/Model/FileDialog.h"

#if defined( SW_PLATFORM_WINDOWS )

namespace sw
{
    wstring WindowsFileDialog::makeFilterText( const FileDialogParams& params )
    {
        // 널이 구분자인 다중 문자열이다 — 널을 데이터로 담으므로 길이를 따로 보관하는 `wstring` 으로 만든다(`fixed_string` 은 첫 널에서 끝난다).
        wstring filterText = StringUtil::utf8ToUTF16( params._description.empty() ? "All Files" : params._description.c_str() );
        filterText.push_back( L'\0' );

        bool bHasPattern{ false };
        for ( const string& ext : params._listFilterExtension )
        {
            if ( ext.empty() )
                continue;
            if ( bHasPattern )
                filterText.push_back( L';' );
            filterText.append( ext[0] == '.' ? L"*" : L"*." );
            filterText.append( StringUtil::utf8ToUTF16( ext.c_str() ) );
            bHasPattern = true;
        }
        if ( bHasPattern == false )
            filterText.append( L"*.*" );

        filterText.push_back( L'\0' );
        filterText.push_back( L'\0' );
        return filterText;
    }

    bool WindowsFileDialog::open( const FileDialogParams& params, vector<string>& outListPath )
    {
        // 다중 선택 결과는 "dir\0file1\0file2\0\0" 처럼 널이 구분자라 맨 배열로 받는다.
        utf16 arrFileBuffer[constant::buffer::kMax8192]{};

        OPENFILENAMEW ofn{};
        ofn.lStructSize  = sizeof( ofn );
        ofn.hwndOwner    = nullptr;
        ofn.lpstrFile    = arrFileBuffer;
        ofn.nMaxFile     = static_cast<DWORD>( constant::buffer::kMax8192 );
        ofn.nFilterIndex = 1;

        wstring titleW;
        if ( params._title.empty() == false )
        {
            titleW         = StringUtil::utf8ToUTF16( params._title.c_str() );
            ofn.lpstrTitle = titleW.c_str();
        }

        wstring initialDirW;
        if ( params._initialFolder.empty() == false )
        {
            const string initialDirNt = PathText::normalizePath( params._initialFolder ).str();
            initialDirW               = StringUtil::utf8ToUTF16( initialDirNt.c_str() );
            ofn.lpstrInitialDir       = initialDirW.c_str();
        }

        const wstring filterText = makeFilterText( params );
        ofn.lpstrFilter          = filterText.c_str();
        // 저장은 새 이름을 받아야 하고 덮어쓰기는 묻는다(Linux 대화상자의 `--confirm-overwrite` 와 같다). 있는 파일만 받는 것은 열기뿐이다(D4-10 B12).
        ofn.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | ( params._type == FileDialogParams::Kind::Save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST );
        if ( params._bEnableMultiselect && params._type == FileDialogParams::Kind::Open )
            ofn.Flags |= OFN_ALLOWMULTISELECT;

        BOOL result = FALSE;
        switch ( params._type )
        {
            case FileDialogParams::Kind::Open:
            {
                result = GetOpenFileNameW( &ofn );
                break;
            }
            case FileDialogParams::Kind::Save:
            {
                result = GetSaveFileNameW( &ofn );
                break;
            }
        }

        if ( result == FALSE )
        {
            // 취소는 확장 오류가 0 이다. 그 밖(다중 선택이 버퍼를 넘음 `FNERR_BUFFERTOOSMALL` 등)은 취소와 섞지 않고 알린다.
            const DWORD extendedError = CommDlgExtendedError();
            if ( extendedError != 0 )
                SW_LOG_ERROR_ID( "WindowsFileDialog.Failed", "The file dialog failed (CommDlgExtendedError %#) - nothing was picked", static_cast<uint32>( extendedError ) );
            return false;
        }

        const utf16* pCurrent = arrFileBuffer;
        if ( pCurrent == nullptr || *pCurrent == L'\0' )
            return false;

        // 다중 선택: "dir\0file1\0file2\0\0" / 단일 선택: "full\path\file\0"
        const wstring first( pCurrent );
        pCurrent += first.size() + 1;
        if ( *pCurrent == L'\0' )
        {
            outListPath.push_back( PathText::normalizePath( StringUtil::utf16ToUTF8( first.c_str() ) ).str() );
        }
        else
        {
            const AbsolutePath folderPath = FileUtil::toDiskPath( PathText::normalizePath( StringUtil::utf16ToUTF8( first.c_str() ) ).str() );
            while ( *pCurrent != L'\0' )
            {
                const wstring fileNameW( pCurrent );
                outListPath.push_back( PathText::normalizePath( folderPath.join( StringUtil::utf16ToUTF8( fileNameW.c_str() ) ).str() ).str() );
                pCurrent += fileNameW.size() + 1;
            }
        }

        return true;
    }
} // namespace sw

#endif
