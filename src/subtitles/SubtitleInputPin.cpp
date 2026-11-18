/*
 *	Copyright (C) 2003-2006 Gabest
 *	http://www.gabest.org
 *
 *  This Program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 *
 *  This Program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with GNU Make; see the file COPYING.  If not, write to
 *  the Free Software Foundation, 675 Mass Ave, Cambridge, MA 02139, USA.
 *  http://www.gnu.org/copyleft/gpl.html
 *
 */

#include "stdafx.h"
#include "SubtitleInputPin.h"
#include "VobSubFile.h"
#include "RTS.h"
#include "SSF.h"
#include "RenderedHdmvSubtitle.h"

#include <climits>
#include <initguid.h>
#include <moreuuids.h>

// our first format id
#define __GAB1__ "GAB1"

// our tags for __GAB1__ (ushort) + size (ushort)

// "lang" + '0'
#define __GAB1_LANGUAGE__ 0
// (int)start+(int)stop+(char*)line+'0'
#define __GAB1_ENTRY__ 1
// L"lang" + '0'
#define __GAB1_LANGUAGE_UNICODE__ 2
// (int)start+(int)stop+(WCHAR*)line+'0'
#define __GAB1_ENTRY_UNICODE__ 3

// same as __GAB1__, but the size is (uint) and only __GAB1_LANGUAGE_UNICODE__ is valid
#define __GAB2__ "GAB2"

// (BYTE*)
#define __GAB1_RAWTEXTSUBTITLE__ 4

CSubtitleInputPin::CSubtitleInputPin(CBaseFilter* pFilter, CCritSec* pLock, CCritSec* pSubLock, HRESULT* phr)
    : CBaseInputPin(NAME("CSubtitleInputPin"), pFilter, pLock, phr, L"Input")
    , m_pSubLock(pSubLock)
{
    m_bCanReconnectWhenActive = TRUE;
}

static bool IsTextSubtitle(const GUID& subtype)
{
    return subtype == MEDIASUBTYPE_UTF8 || subtype == MEDIASUBTYPE_SSA
           || subtype == MEDIASUBTYPE_ASS || subtype == MEDIASUBTYPE_ASS2;
}

static bool HasTextSubtitleBOM(const BYTE* pHeader, int len)
{
    return (len >= 3 && pHeader[0] == 0xef && pHeader[1] == 0xbb && pHeader[2] == 0xbf)
           || (len >= 2 && ((pHeader[0] == 0xff && pHeader[1] == 0xfe)
                           || (pHeader[0] == 0xfe && pHeader[1] == 0xff)));
}

static HRESULT GetSubtitleFormat(const CMediaType& mt, const SUBTITLEINFO*& psi, BYTE*& pHeader, int& len)
{
    psi = NULL;
    pHeader = NULL;
    len = 0;

    // The old pin did not check the format GUID. Keep accepting an unlabeled
    // SUBTITLEINFO, but never reinterpret another explicitly declared format.
    if(mt.formattype != FORMAT_SubtitleInfo && mt.formattype != FORMAT_None && mt.formattype != GUID_NULL)
        return VFW_E_INVALIDMEDIATYPE;

    if(mt.cbFormat == 0)
    {
        // Text and bitmap streams can use defaults without codec private data.
        // SSF requires SUBTITLEINFO both here and when reopening on NewSegment.
        return mt.subtype == MEDIASUBTYPE_SSF ? VFW_E_INVALIDMEDIATYPE : S_OK;
    }

    if(mt.pbFormat == NULL || mt.cbFormat < sizeof(SUBTITLEINFO))
        return VFW_E_INVALIDMEDIATYPE;

    psi = (const SUBTITLEINFO*)mt.pbFormat;
    DWORD offset = psi->dwOffset;
    // Preserve the old text/bitmap fallback for metadata-only zero-offset blocks.
    if(offset == 0 && mt.cbFormat == sizeof(SUBTITLEINFO) && mt.subtype != MEDIASUBTYPE_SSF)
        offset = mt.cbFormat;

    if(offset < sizeof(SUBTITLEINFO) || offset > mt.cbFormat)
        return VFW_E_INVALIDMEDIATYPE;

    const DWORD headerLength = mt.cbFormat - offset;
    const bool text = IsTextSubtitle(mt.subtype);
    if(headerLength > (DWORD)(text ? INT_MAX - 3 : INT_MAX))
        return VFW_E_INVALIDMEDIATYPE;

    pHeader = mt.pbFormat + offset;
    len = (int)headerLength;
    if(text || mt.subtype == MEDIASUBTYPE_SSF)
    {
        // UTF-32LE shares its first two bytes with UTF-16LE. Reject it before
        // BOM detection; neither text renderer supports UTF-32.
        if(len >= 4 && ((pHeader[0] == 0xff && pHeader[1] == 0xfe && pHeader[2] == 0 && pHeader[3] == 0)
                        || (pHeader[0] == 0 && pHeader[1] == 0 && pHeader[2] == 0xfe && pHeader[3] == 0xff)))
            return VFW_E_INVALIDMEDIATYPE;

        if(len >= 2 && ((pHeader[0] == 0xff && pHeader[1] == 0xfe)
                        || (pHeader[0] == 0xfe && pHeader[1] == 0xff)) && (len & 1))
            return VFW_E_INVALIDMEDIATYPE;
    }

    return S_OK;
}

HRESULT CSubtitleInputPin::CheckMediaType(const CMediaType* pmt)
{
    if(pmt == NULL) return E_POINTER;

    if(pmt->majortype == MEDIATYPE_Text)
        return pmt->subtype == MEDIASUBTYPE_NULL || pmt->subtype == FOURCCMap((DWORD)0) ? S_OK : E_FAIL;

    if(pmt->majortype != MEDIATYPE_Subtitle
       || !(IsTextSubtitle(pmt->subtype) || pmt->subtype == MEDIASUBTYPE_SSF
            || pmt->subtype == MEDIASUBTYPE_VOBSUB || pmt->subtype == MEDIASUBTYPE_HDMVSUB
            || pmt->subtype == MEDIASUBTYPE_DVB_SUBTITLES))
        return E_FAIL;

    const SUBTITLEINFO* psi;
    BYTE* pHeader;
    int len;
    return GetSubtitleFormat(*pmt, psi, pHeader, len);
}

HRESULT CSubtitleInputPin::InitializeSubStream(const CMediaType& mt, IPin* pConnector, CComPtr<ISubStream>& pSubStream)
{
    // Build privately so a failed header cannot replace the installed decoder.
    if(mt.majortype == MEDIATYPE_Text)
    {
        if(!(pSubStream = DNew CRenderedTextSubtitle(m_pSubLock))) return E_OUTOFMEMORY;
        CRenderedTextSubtitle* pRTS = (CRenderedTextSubtitle*)(ISubStream*)pSubStream;
        pRTS->m_name = CString(GetPinName(pConnector)) + _T(" (embeded)");
        pRTS->m_dstScreenSize = CSize(384, 288);
        pRTS->CreateDefaultStyle(DEFAULT_CHARSET);
    }
    else if(mt.majortype == MEDIATYPE_Subtitle)
    {
        const SUBTITLEINFO* psi;
        BYTE* pHeader;
        int headerLength;
        HRESULT hr = GetSubtitleFormat(mt, psi, pHeader, headerLength);
        if(FAILED(hr)) return hr;

        CString name;
        LCID lcid = 0;
        if(psi != NULL)
        {
            CHAR language[countof(psi->IsoLang) + 1] = {};
            WCHAR trackName[countof(psi->TrackName) + 1] = {};
            memcpy(language, psi->IsoLang, sizeof(psi->IsoLang));
            memcpy(trackName, psi->TrackName, sizeof(psi->TrackName));

            name = ISO6392ToLanguage(language);
            lcid = ISO6392ToLcid(language);
            if(name.IsEmpty()) name = _T("Unknown");
            if(trackName[0] != 0) name += _T(" (") + CString(trackName) + _T(")");
        }

        if(mt.subtype == MEDIASUBTYPE_UTF8
           /*|| mt.subtype == MEDIASUBTYPE_USF*/
           || mt.subtype == MEDIASUBTYPE_SSA
           || mt.subtype == MEDIASUBTYPE_ASS
           || mt.subtype == MEDIASUBTYPE_ASS2)
        {
            if(!(pSubStream = DNew CRenderedTextSubtitle(m_pSubLock))) return E_OUTOFMEMORY;
            CRenderedTextSubtitle* pRTS = (CRenderedTextSubtitle*)(ISubStream*)pSubStream;
            pRTS->m_name = name;
            pRTS->m_lcid = lcid;
            pRTS->m_dstScreenSize = CSize(384, 288);
            pRTS->CreateDefaultStyle(DEFAULT_CHARSET);

            if(headerLength > 0)
            {
                CAutoVectorPtr<BYTE> utf8Header;
                if(!HasTextSubtitleBOM(pHeader, headerLength))
                {
                    // CodecPrivate without a BOM is UTF-8. Add its marker in
                    // separate storage, not in SUBTITLEINFO or the original type.
                    if(!utf8Header.Allocate(headerLength + 3)) return E_OUTOFMEMORY;
                    utf8Header[0] = 0xef;
                    utf8Header[1] = 0xbb;
                    utf8Header[2] = 0xbf;
                    memcpy((BYTE*)utf8Header + 3, pHeader, headerLength);
                    pHeader = utf8Header;
                    headerLength += 3;
                }

                if(!pRTS->Open(pHeader, headerLength, DEFAULT_CHARSET, name))
                    return VFW_E_INVALIDMEDIATYPE;
            }

        }
        else if(mt.subtype == MEDIASUBTYPE_SSF)
        {
            if(!(pSubStream = DNew ssf::CRenderer(m_pSubLock))) return E_OUTOFMEMORY;
            ssf::CRenderer* pSSF = (ssf::CRenderer*)(ISubStream*)pSubStream;
            if(!pSSF->Open(ssf::MemoryInputStream(pHeader, headerLength, false, false), name))
                return VFW_E_INVALIDMEDIATYPE;
        }
        else if(mt.subtype == MEDIASUBTYPE_VOBSUB)
        {
            if(!(pSubStream = DNew CVobSubStream(m_pSubLock))) return E_OUTOFMEMORY;
            CVobSubStream* pVSS = (CVobSubStream*)(ISubStream*)pSubStream;
            pVSS->Open(name, pHeader, headerLength);
        }
        else if(mt.subtype == MEDIASUBTYPE_HDMVSUB || mt.subtype == MEDIASUBTYPE_DVB_SUBTITLES)
        {
            const SUBTITLE_TYPE type = mt.subtype == MEDIASUBTYPE_HDMVSUB ? ST_HDMV : ST_DVB;
            if(!(pSubStream = DNew CRenderedHdmvSubtitle(m_pSubLock, type))) return E_OUTOFMEMORY;
            // Dynamic replacement inherits the current segment without clearing
            // the new text header or notifying unrelated subtitle pins.
            CRenderedHdmvSubtitle* pHdmv = (CRenderedHdmvSubtitle*)(ISubStream*)pSubStream;
            pHdmv->NewSegment(m_tStart, m_tStop, m_dRate);
        }
    }

    if(!pSubStream || pSubStream->GetStreamCount() <= 0) return VFW_E_INVALIDMEDIATYPE;
    return S_OK;
}

HRESULT CSubtitleInputPin::SetMediaType(const CMediaType* pmt)
{
    // Lock order: filter -> pin receive -> queue -> subtitle. Never first
    // acquire the filter lock while holding the pin lock, or enter a queue
    // callback with the subtitle lock held.
    CAutoLock filterLock(m_pLock);
    CAutoLock receiveLock(&m_csReceive);

    HRESULT hr = CheckMediaType(pmt);
    if(hr != S_OK) return hr;

    // CBasePin::SetMediaType only copies m_mt, freeing it first. Stage that copy
    // and transfer ownership instead, so rollback never needs allocation.
    CMediaType newType;
    hr = newType.Set(*pmt);
    if(FAILED(hr))
    {
        // CopyMediaType has not AddRef'd pUnk if format allocation failed.
        newType.pUnk = NULL;
        return hr;
    }
    CComPtr<ISubStream> pNewSubStream;
    hr = InitializeSubStream(newType, m_Connected, pNewSubStream);
    if(FAILED(hr)) return hr;

    CMediaType oldType;
    static_cast<AM_MEDIA_TYPE&>(oldType) = static_cast<const AM_MEDIA_TYPE&>(m_mt);
    static_cast<AM_MEDIA_TYPE&>(m_mt) = static_cast<const AM_MEDIA_TYPE&>(newType);
    ZeroMemory(static_cast<AM_MEDIA_TYPE*>(&newType), sizeof(AM_MEDIA_TYPE));

    CComPtr<ISubStream> pOldSubStream = m_pSubStream;
    // GetSubStream is read under the queue lock by Open. Publish under the
    // subtitle lock, releasing it before entering any queue callback.
    {
        CAutoLock subtitleLock(m_pSubLock);
        m_pSubStream = pNewSubStream;
    }
    // First connection joins the stream list only in CompleteConnect.
    // Reconnection replaces in place, retaining order and the local index.
    if(pOldSubStream) hr = ReplaceSubStream(pOldSubStream, pNewSubStream);
    if(FAILED(hr))
    {
        FreeMediaType(m_mt);
        static_cast<AM_MEDIA_TYPE&>(m_mt) = static_cast<const AM_MEDIA_TYPE&>(oldType);
        ZeroMemory(static_cast<AM_MEDIA_TYPE*>(&oldType), sizeof(AM_MEDIA_TYPE));
        CAutoLock subtitleLock(m_pSubLock);
        m_pSubStream = pOldSubStream;
        return hr;
    }

    return S_OK;
}

HRESULT CSubtitleInputPin::CompleteConnect(IPin* pReceivePin)
{
    CAutoLock filterLock(m_pLock);
    CAutoLock receiveLock(&m_csReceive);

    HRESULT hr = __super::CompleteConnect(pReceivePin);
    if(FAILED(hr)) return hr;
    if(!m_pSubStream) return VFW_E_INVALIDMEDIATYPE;
    AddSubStream(m_pSubStream);
    return S_OK;
}

HRESULT CSubtitleInputPin::BreakConnect()
{
    CAutoLock filterLock(m_pLock);
    CAutoLock receiveLock(&m_csReceive);

    CComPtr<ISubStream> pOldSubStream;
    {
        CAutoLock subtitleLock(m_pSubLock);
        pOldSubStream = m_pSubStream;
        m_pSubStream = NULL;
    }
    // Revoke the pin snapshot before list removal, so concurrent Open cannot
    // republish a disconnected stream. Keep it alive until removal completes.
    RemoveSubStream(pOldSubStream);

    ASSERT(IsStopped());

    return __super::BreakConnect();
}

STDMETHODIMP CSubtitleInputPin::ReceiveConnection(IPin* pConnector, const AM_MEDIA_TYPE* pmt)
{
    CheckPointer(pConnector, E_POINTER);
    CheckPointer(pmt, E_POINTER);
    CAutoLock filterLock(m_pLock);
    CAutoLock receiveLock(&m_csReceive);

    if(!m_Connected) return __super::ReceiveConnection(pConnector, pmt);
    // An existing connection may renegotiate with its own upstream pin. A
    // different peer must disconnect first and negotiate a new allocator.
    if(pConnector != m_Connected) return VFW_E_ALREADY_CONNECTED;
    if(!IsStopped() && !m_bCanReconnectWhenActive) return VFW_E_NOT_STOPPED;

    HRESULT hr = CheckConnect(pConnector);
    if(FAILED(hr)) return hr;

    // Keep the old connection/list entry until both header and type commit
    // succeed. Base ReceiveConnection cannot do this for an already-connected
    // pin: clearing it first would invoke BreakConnect on any failed attempt.
    CComPtr<IPin> oldConnector;
    oldConnector.Attach(m_Connected);
    CComPtr<IPin> newConnector = pConnector;
    m_Connected = newConnector.Detach();
    hr = SetMediaType((const CMediaType*)pmt);
    if(FAILED(hr))
    {
        m_Connected->Release();
        m_Connected = oldConnector.Detach();
    }
    // Success retains the negotiated allocator, as the old active-reconnection
    // path did; oldConnector releases the previous pin without Remove+Add.
    return hr;
}

STDMETHODIMP CSubtitleInputPin::NewSegment(REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate)
{
    CAutoLock cAutoLock(&m_csReceive);

    if(!m_Connected || !m_pSubStream) return VFW_E_NOT_CONNECTED;
    if(m_mt.majortype == MEDIATYPE_Text
       || m_mt.majortype == MEDIATYPE_Subtitle
       && (m_mt.subtype == MEDIASUBTYPE_UTF8
           /*|| m_mt.subtype == MEDIASUBTYPE_USF*/
           || m_mt.subtype == MEDIASUBTYPE_SSA
           || m_mt.subtype == MEDIASUBTYPE_ASS
           || m_mt.subtype == MEDIASUBTYPE_ASS2))
    {
        CAutoLock cAutoLock(m_pSubLock);
        CRenderedTextSubtitle* pRTS = (CRenderedTextSubtitle*)(ISubStream*)m_pSubStream;
        pRTS->RemoveAll();
        pRTS->CreateSegments();
    }
    else if(m_mt.majortype == MEDIATYPE_Subtitle && m_mt.subtype == MEDIASUBTYPE_SSF)
    {
        CAutoLock cAutoLock(m_pSubLock);
        ssf::CRenderer* pSSF = (ssf::CRenderer*)(ISubStream*)m_pSubStream;
        // LAME, implement RemoveSubtitles
        DWORD dwOffset = ((SUBTITLEINFO*)m_mt.pbFormat)->dwOffset;
        pSSF->Open(ssf::MemoryInputStream(m_mt.pbFormat + dwOffset, m_mt.cbFormat - dwOffset, false, false), _T(""));
        // pSSF->RemoveSubtitles();
    }
    else if(m_mt.majortype == MEDIATYPE_Subtitle && (m_mt.subtype == MEDIASUBTYPE_VOBSUB))
    {
        CAutoLock cAutoLock(m_pSubLock);
        CVobSubStream* pVSS = (CVobSubStream*)(ISubStream*)m_pSubStream;
        pVSS->RemoveAll();
    }
    else if(m_mt.majortype == MEDIATYPE_Subtitle && (m_mt.subtype == MEDIASUBTYPE_HDMVSUB || m_mt.subtype == MEDIASUBTYPE_DVB_SUBTITLES))
    {
        CAutoLock cAutoLock(m_pSubLock);
        CRenderedHdmvSubtitle* pHdmvSubtitle = (CRenderedHdmvSubtitle*)(ISubStream*)m_pSubStream;
        pHdmvSubtitle->NewSegment(tStart, tStop, dRate);
    }

    return __super::NewSegment(tStart, tStop, dRate);
}

[uuid("D3D92BC3-713B-451B-9122-320095D51EA5")]
interface IMpeg2DemultiplexerTesting :
public IUnknown
{
    STDMETHOD(GetMpeg2StreamType)(ULONG* plType) = NULL;
    STDMETHOD(toto)() = NULL;
};


STDMETHODIMP CSubtitleInputPin::Receive(IMediaSample* pSample)
{
    // Synchronize sample properties and decoder access with pin reconnection,
    // without holding the filter's control lock throughout the streaming path.
    CAutoLock cAutoLock(&m_csReceive);

    if(!m_Connected || !m_pSubStream) return VFW_E_NOT_CONNECTED;
    HRESULT hr = __super::Receive(pSample);
    if(hr != S_OK) return hr;

    REFERENCE_TIME tStart, tStop;
    pSample->GetTime(&tStart, &tStop);
    tStart += m_tStart;
    tStop += m_tStart;

    BYTE* pData = NULL;
    hr = pSample->GetPointer(&pData);
    if(FAILED(hr) || pData == NULL) return hr;

    int len = pSample->GetActualDataLength();

    bool fInvalidate = false;

    if(m_mt.majortype == MEDIATYPE_Text)
    {
        CAutoLock cAutoLock(m_pSubLock);
        CRenderedTextSubtitle* pRTS = (CRenderedTextSubtitle*)(ISubStream*)m_pSubStream;

        if(!strncmp((char*)pData, __GAB1__, strlen(__GAB1__)))
        {
            char* ptr = (char*)&pData[strlen(__GAB1__)+1];
            char* end = (char*)&pData[len];

            while(ptr < end)
            {
                WORD tag = *((WORD*)(ptr));
                ptr += 2;
                WORD size = *((WORD*)(ptr));
                ptr += 2;

                if(tag == __GAB1_LANGUAGE__)
                {
                    pRTS->m_name = CString(ptr);
                }
                else if(tag == __GAB1_ENTRY__)
                {
                    pRTS->Add(AToW(&ptr[8]), false, *(int*)ptr, *(int*)(ptr + 4));
                    fInvalidate = true;
                }
                else if(tag == __GAB1_LANGUAGE_UNICODE__)
                {
                    pRTS->m_name = (WCHAR*)ptr;
                }
                else if(tag == __GAB1_ENTRY_UNICODE__)
                {
                    pRTS->Add((WCHAR*)(ptr + 8), true, *(int*)ptr, *(int*)(ptr + 4));
                    fInvalidate = true;
                }

                ptr += size;
            }
        }
        else if(!strncmp((char*)pData, __GAB2__, strlen(__GAB2__)))
        {
            char* ptr = (char*)&pData[strlen(__GAB2__)+1];
            char* end = (char*)&pData[len];

            while(ptr < end)
            {
                WORD tag = *((WORD*)(ptr));
                ptr += 2;
                DWORD size = *((DWORD*)(ptr));
                ptr += 4;

                if(tag == __GAB1_LANGUAGE_UNICODE__)
                {
                    pRTS->m_name = (WCHAR*)ptr;
                }
                else if(tag == __GAB1_RAWTEXTSUBTITLE__)
                {
                    pRTS->Open((BYTE*)ptr, size, DEFAULT_CHARSET, pRTS->m_name);
                    fInvalidate = true;
                }

                ptr += size;
            }
        }
        else if(pData != 0 && len > 1 && *pData != 0)
        {
            CStringA str((char*)pData, len);

            str.Replace("\r\n", "\n");
            str.Trim();

            if(!str.IsEmpty())
            {
                pRTS->Add(AToW(str), false, (int)(tStart / 10000), (int)(tStop / 10000));
                fInvalidate = true;
            }
        }
    }
    else if(m_mt.majortype == MEDIATYPE_Subtitle)
    {
        CAutoLock cAutoLock(m_pSubLock);

        if(m_mt.subtype == MEDIASUBTYPE_UTF8)
        {
            CRenderedTextSubtitle* pRTS = (CRenderedTextSubtitle*)(ISubStream*)m_pSubStream;

            CStringW str = UTF8To16(CStringA((LPCSTR)pData, len)).Trim();
            if(!str.IsEmpty())
            {
                pRTS->Add(str, true, (int)(tStart / 10000), (int)(tStop / 10000));
                fInvalidate = true;
            }
        }
        else if(m_mt.subtype == MEDIASUBTYPE_SSA || m_mt.subtype == MEDIASUBTYPE_ASS || m_mt.subtype == MEDIASUBTYPE_ASS2)
        {
            CRenderedTextSubtitle* pRTS = (CRenderedTextSubtitle*)(ISubStream*)m_pSubStream;

            CStringW str = UTF8To16(CStringA((LPCSTR)pData, len)).Trim();
            if(!str.IsEmpty())
            {
                STSEntry stse;

                int fields = m_mt.subtype == MEDIASUBTYPE_ASS2 ? 10 : 9;

                CAtlList<CStringW> sl;
                Explode(str, sl, ',', fields);
                if(sl.GetCount() == fields)
                {
                    stse.readorder = wcstol(sl.RemoveHead(), NULL, 10);
                    stse.layer = wcstol(sl.RemoveHead(), NULL, 10);
                    stse.style = sl.RemoveHead();
                    stse.actor = sl.RemoveHead();
                    stse.marginRect.left = wcstol(sl.RemoveHead(), NULL, 10);
                    stse.marginRect.right = wcstol(sl.RemoveHead(), NULL, 10);
                    stse.marginRect.top = stse.marginRect.bottom = wcstol(sl.RemoveHead(), NULL, 10);
                    if(fields == 10) stse.marginRect.bottom = wcstol(sl.RemoveHead(), NULL, 10);
                    stse.effect = sl.RemoveHead();
                    stse.str = sl.RemoveHead();
                }

                if(!stse.str.IsEmpty())
                {
                    pRTS->Add(stse.str, true, (int)(tStart / 10000), (int)(tStop / 10000),
                              stse.style, stse.actor, stse.effect, stse.marginRect, stse.layer, stse.readorder);
                    fInvalidate = true;
                }
            }
        }
        else if(m_mt.subtype == MEDIASUBTYPE_SSF)
        {
            ssf::CRenderer* pSSF = (ssf::CRenderer*)(ISubStream*)m_pSubStream;

            CStringW str = UTF8To16(CStringA((LPCSTR)pData, len)).Trim();
            if(!str.IsEmpty())
            {
                pSSF->Append(tStart, tStop, str);
                fInvalidate = true;
            }
        }
        else if(m_mt.subtype == MEDIASUBTYPE_VOBSUB)
        {
            CVobSubStream* pVSS = (CVobSubStream*)(ISubStream*)m_pSubStream;
            pVSS->Add(tStart, tStop, pData, len);
        }
        else if(m_mt.subtype == MEDIASUBTYPE_HDMVSUB || m_mt.subtype == MEDIASUBTYPE_DVB_SUBTITLES)
        {
//CComPtr<IReferenceClock>	pClock;
//m_pFilter->GetSyncSource(&pClock);
//CComPtr<IMpeg2DemultiplexerTesting>	 iTest;
//pClock->QueryInterface(__uuidof(IMpeg2DemultiplexerTesting), (void**)&iTest);
//ULONG ul;
//iTest->GetMpeg2StreamType(&ul);
            CAutoLock cAutoLock(m_pSubLock);
            CRenderedHdmvSubtitle* pHdmvSubtitle = (CRenderedHdmvSubtitle*)(ISubStream*)m_pSubStream;
            pHdmvSubtitle->ParseSample(pSample);
        }
    }

    if(fInvalidate)
    {
        TRACE(_T("InvalidateSubtitle(%I64d, ..)\n"), tStart);
        // IMPORTANT: m_pSubLock must not be locked when calling this
        InvalidateSubtitle(tStart, m_pSubStream);
    }

    hr = S_OK;

    return hr;
}


