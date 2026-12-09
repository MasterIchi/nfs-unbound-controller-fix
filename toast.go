package main

// In-game popup: a small topmost, click-through, non-focus-stealing window
// drawn with plain Win32/GDI. Shows over games in Borderless/Windowed mode.

import (
	"runtime"
	"sync"
	"syscall"
	"unsafe"
)

var (
	user32 = syscall.NewLazyDLL("user32.dll")
	gdi32  = syscall.NewLazyDLL("gdi32.dll")
	k32    = syscall.NewLazyDLL("kernel32.dll")

	pRegisterClassEx  = user32.NewProc("RegisterClassExW")
	pCreateWindowEx   = user32.NewProc("CreateWindowExW")
	pDefWindowProc    = user32.NewProc("DefWindowProcW")
	pShowWindow       = user32.NewProc("ShowWindow")
	pGetMessage       = user32.NewProc("GetMessageW")
	pTranslateMessage = user32.NewProc("TranslateMessage")
	pDispatchMessage  = user32.NewProc("DispatchMessageW")
	pPostQuitMessage  = user32.NewProc("PostQuitMessage")
	pDestroyWindow    = user32.NewProc("DestroyWindow")
	pSetTimer         = user32.NewProc("SetTimer")
	pBeginPaint       = user32.NewProc("BeginPaint")
	pEndPaint         = user32.NewProc("EndPaint")
	pFillRect         = user32.NewProc("FillRect")
	pDrawText         = user32.NewProc("DrawTextW")
	pGetSystemMetrics = user32.NewProc("GetSystemMetrics")
	pSetLayeredAttr   = user32.NewProc("SetLayeredWindowAttributes")
	pSetWindowRgn     = user32.NewProc("SetWindowRgn")
	pSetDPIAware      = user32.NewProc("SetProcessDPIAware")
	pGetDC            = user32.NewProc("GetDC")
	pReleaseDC        = user32.NewProc("ReleaseDC")
	pCreateSolidBrush = gdi32.NewProc("CreateSolidBrush")
	pCreateFont       = gdi32.NewProc("CreateFontW")
	pSelectObject     = gdi32.NewProc("SelectObject")
	pDeleteObject     = gdi32.NewProc("DeleteObject")
	pSetTextColor     = gdi32.NewProc("SetTextColor")
	pSetBkMode        = gdi32.NewProc("SetBkMode")
	pCreateRoundRect  = gdi32.NewProc("CreateRoundRectRgn")
	pGetDeviceCaps    = gdi32.NewProc("GetDeviceCaps")
	pGetModuleHandle  = k32.NewProc("GetModuleHandleW")
)

type rect struct{ L, T, R, B int32 }
type paintStruct struct {
	hdc       uintptr
	erase     int32
	rc        rect
	restore   int32
	incUpdate int32
	reserved  [32]byte
}
type wndClassEx struct {
	size, style            uint32
	wndProc                uintptr
	clsExtra, wndExtra     int32
	inst, icon, cursor, bg uintptr
	menu, class            *uint16
	iconSm                 uintptr
}
type msg struct {
	hwnd    uintptr
	message uint32
	wp, lp  uintptr
	time    uint32
	x, y    int32
	priv    uint32
}

// Toast kinds
const (
	ToastInfo = iota
	ToastOK
	ToastFail
	ToastWait
)

var (
	toastQ     = make(chan [3]any, 8)
	toastOnce  sync.Once
	className  = syscall.StringToUTF16Ptr("cynexcToast")
	curTitle   string
	curBody    string
	curKind    int
	scale      = 1.0
	wndProcPtr uintptr
)

func bgr(hex uint32) uintptr { // 0xRRGGBB -> COLORREF
	return uintptr((hex>>16)&0xFF | (hex & 0xFF00) | (hex&0xFF)<<16)
}
func px(v int) int32 { return int32(float64(v) * scale) }

func wndProc(hwnd, m, wp, lp uintptr) uintptr {
	switch m {
	case 0x000F: // WM_PAINT
		var ps paintStruct
		hdc, _, _ := pBeginPaint.Call(hwnd, uintptr(unsafe.Pointer(&ps)))
		w, h := px(440), px(86)
		bg, _, _ := pCreateSolidBrush.Call(bgr(0x0B0F14))
		r := rect{0, 0, w, h}
		pFillRect.Call(hdc, uintptr(unsafe.Pointer(&r)), bg)
		pDeleteObject.Call(bg)
		accent := map[int]uint32{ToastInfo: 0x22D3EE, ToastOK: 0xA3E635, ToastFail: 0xEF4444, ToastWait: 0xF59E0B}[curKind]
		ab, _, _ := pCreateSolidBrush.Call(bgr(accent))
		bar := rect{0, 0, px(6), h}
		pFillRect.Call(hdc, uintptr(unsafe.Pointer(&bar)), ab)
		pDeleteObject.Call(ab)
		pSetBkMode.Call(hdc, 1) // TRANSPARENT
		face := syscall.StringToUTF16Ptr("Segoe UI")
		ft, _, _ := pCreateFont.Call(uintptr(-px(21)), 0, 0, 0, 600, 0, 0, 0, 1, 0, 0, 5, 0, uintptr(unsafe.Pointer(face)))
		fb, _, _ := pCreateFont.Call(uintptr(-px(16)), 0, 0, 0, 400, 0, 0, 0, 1, 0, 0, 5, 0, uintptr(unsafe.Pointer(face)))
		fs, _, _ := pCreateFont.Call(uintptr(-px(11)), 0, 0, 0, 600, 0, 0, 0, 1, 0, 0, 5, 0, uintptr(unsafe.Pointer(face)))
		old, _, _ := pSelectObject.Call(hdc, ft)
		pSetTextColor.Call(hdc, bgr(0xF4F6F8))
		t := syscall.StringToUTF16Ptr(curTitle)
		rt := rect{px(22), px(14), w - px(80), px(42)}
		pDrawText.Call(hdc, uintptr(unsafe.Pointer(t)), ^uintptr(0), uintptr(unsafe.Pointer(&rt)), 0x20|0x8000) // SINGLELINE|END_ELLIPSIS
		pSelectObject.Call(hdc, fb)
		pSetTextColor.Call(hdc, bgr(0xB8BEC6))
		b := syscall.StringToUTF16Ptr(curBody)
		rb := rect{px(22), px(44), w - px(16), h - px(8)}
		pDrawText.Call(hdc, uintptr(unsafe.Pointer(b)), ^uintptr(0), uintptr(unsafe.Pointer(&rb)), 0x20|0x8000)
		pSelectObject.Call(hdc, fs)
		pSetTextColor.Call(hdc, bgr(accent))
		tag := syscall.StringToUTF16Ptr("cynexc")
		rs := rect{w - px(80), px(16), w - px(16), px(36)}
		pDrawText.Call(hdc, uintptr(unsafe.Pointer(tag)), ^uintptr(0), uintptr(unsafe.Pointer(&rs)), 0x20|0x2) // SINGLELINE|RIGHT
		pSelectObject.Call(hdc, old)
		pDeleteObject.Call(ft)
		pDeleteObject.Call(fb)
		pDeleteObject.Call(fs)
		pEndPaint.Call(hwnd, uintptr(unsafe.Pointer(&ps)))
		return 0
	case 0x0113: // WM_TIMER
		pDestroyWindow.Call(hwnd)
		return 0
	case 0x0002: // WM_DESTROY
		pPostQuitMessage.Call(0)
		return 0
	}
	r, _, _ := pDefWindowProc.Call(hwnd, m, wp, lp)
	return r
}

func toastLoop() {
	runtime.LockOSThread()
	pSetDPIAware.Call()
	if dc, _, _ := pGetDC.Call(0); dc != 0 {
		if d, _, _ := pGetDeviceCaps.Call(dc, 88); d > 0 { // LOGPIXELSX
			scale = float64(d) / 96
		}
		pReleaseDC.Call(0, dc)
	}
	inst, _, _ := pGetModuleHandle.Call(0)
	wndProcPtr = syscall.NewCallback(wndProc)
	wc := wndClassEx{wndProc: wndProcPtr, inst: inst, class: className}
	wc.size = uint32(unsafe.Sizeof(wc))
	pRegisterClassEx.Call(uintptr(unsafe.Pointer(&wc)))

	for t := range toastQ {
		curTitle, curBody, curKind = t[0].(string), t[1].(string), t[2].(int)
		sw, _, _ := pGetSystemMetrics.Call(0) // SM_CXSCREEN
		w, h := px(440), px(86)
		x, y := (int32(sw)-w)/2, px(36)
		// TOPMOST | TOOLWINDOW | NOACTIVATE | LAYERED | TRANSPARENT (click-through)
		ex := uintptr(0x8 | 0x80 | 0x08000000 | 0x80000 | 0x20)
		hwnd, _, _ := pCreateWindowEx.Call(ex, uintptr(unsafe.Pointer(className)), 0, 0x80000000, // WS_POPUP
			uintptr(x), uintptr(y), uintptr(w), uintptr(h), 0, 0, inst, 0)
		if hwnd == 0 {
			continue
		}
		pSetLayeredAttr.Call(hwnd, 0, 240, 2) // LWA_ALPHA
		rgn, _, _ := pCreateRoundRect.Call(0, 0, uintptr(w+1), uintptr(h+1), uintptr(px(18)), uintptr(px(18)))
		pSetWindowRgn.Call(hwnd, rgn, 1)
		pShowWindow.Call(hwnd, 4) // SW_SHOWNOACTIVATE
		pSetTimer.Call(hwnd, 1, 4500, 0)
		var m msg
		for {
			r, _, _ := pGetMessage.Call(uintptr(unsafe.Pointer(&m)), 0, 0, 0)
			if int32(r) <= 0 {
				break
			}
			pTranslateMessage.Call(uintptr(unsafe.Pointer(&m)))
			pDispatchMessage.Call(uintptr(unsafe.Pointer(&m)))
		}
	}
}

// Toast shows an in-game popup (queued, one at a time, ~4.5s each).
func Toast(title, body string, kind int) {
	toastOnce.Do(func() { go toastLoop() })
	mu.Lock()
	on := cfg.Popups
	mu.Unlock()
	if !on {
		return
	}
	select {
	case toastQ <- [3]any{title, body, kind}:
	default:
	}
}
