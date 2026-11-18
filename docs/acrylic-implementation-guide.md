# Windows 11 Acrylic Blur & Transparency: Architecture, Methodology & Styling Reference

This document is the definitive technical reference for the Windows 11 Acrylic blur and transparency system in **Idle Dimmer**. It details the exact Windows APIs used, the mathematical derivations of tint colors and opacities, the compositing architecture, the absence of third-party runtimes, the low-level COM and P/Invoke signatures, and the hard-learned engineering methodology that transitioned the application from a rejected software capture pipeline to a native, hardware-accelerated Windows Composition engine.

---

## 1. Executive Summary & Quick Reference

| Dimension | Architectural Decision in Idle Dimmer |
|---|---|
| **Primary API** | `Windows.UI.Composition` (WinRT Visual Layer via raw C++ ABI) |
| **Window Host Interop** | `ICompositorDesktopInterop::CreateDesktopWindowTarget` attached to standard Win32 `HWND` |
| **Backdrop Sampling** | `ICompositor3::CreateHostBackdropBrush` (OS-managed desktop sampling and blur) |
| **DWM Window Attributes** | `DWMWA_USE_HOSTBACKDROPBRUSH (17)`, `DWMWA_SYSTEMBACKDROP_TYPE (38, DWMSBT_NONE)`, `DWMWA_CLOAK (13)`, `DWMWA_TRANSITIONS_FORCEDISABLED (3)` |
| **Window Style** | `WS_EX_NOREDIRECTIONBITMAP` during active native session |
| **Effect Graph** | Direct2D Effect Graph (`CLSID_D2D1Flood`, `CLSID_D2D1Blend`, `CLSID_D2D1Border`, `CLSID_D2D1Opacity`, `CLSID_D2D1Composite`) |
| **Blend Mode Inversion** | `D2D1_BLEND_MODE_COLOR` used for Luminosity; `D2D1_BLEND_MODE_LUMINOSITY` used for Color (Microsoft ABI swap) |
| **Noise Texture** | Microsoft original 256×256 PNG embedded in binary; tiled via `D2D1_BORDER_EDGE_MODE_WRAP`; 2% opacity (+1.9 luma lift) |
| **UI Composition Model** | **Per-Window** backdrop root visual (`ISpriteVisual`); **Per-Window** transparent controls child visual sampling a DXGI swapchain |
| **GDI Alpha Extraction** | Dual-rendering over black (`0xFF000000`) and white (`0xFFFFFFFF`) DIBs (`PaintPanelOverlay`) to recover coverage and text subpixel AA |
| **Package / Framework Dependencies** | **ZERO.** No NuGet packages, no Windows App SDK, no WinUI XAML runtime, no .NET runtime, no C++/WinRT projections |
| **Native OS DLLs Used** | `CoreMessaging.dll`, `dwmapi.dll`, `d3d11.dll`, `dxgi.dll`, `dcomp.dll`, `windowscodecs.dll`, `ole32.dll` |
| **Animation Engine** | Windows Animation Manager (WAM: `UIAnimationManager`) paced by `DCompositionWaitForCompositorClock` (`dcomp.dll`) |

---

## 2. API Selection: What We Used and What Was Rejected

When building a high-fidelity Windows 11 flyout in a lightweight, native Win32 application, multiple transparency and blur mechanisms exist in the Windows OS history. Here is how each was evaluated:

### 2.1 Rejected Alternative: DWM BlurBehind (`DwmEnableBlurBehindWindow`)
* **Mechanism**: The legacy Windows Vista / Windows 7 Aero glass API (`dwmapi.dll`).
* **Why Rejected**: Deprecated since Windows 8. In Windows 10 and 11, calling `DwmEnableBlurBehindWindow` produces an opaque or glitchy black rectangle with no acrylic noise, luminosity blending, or modern Fluent styling.

### 2.2 Rejected Alternative: Undocumented Accent Policy (`SetWindowCompositionAttribute`)
* **Mechanism**: Undocumented API exported by `user32.dll`, using `WCA_ACCENT_POLICY (19)` with `ACCENT_ENABLE_ACRYLICBLURBEHIND (4)`.
* **Why Rejected**: Introduced in Windows 10 build 1703. While functional for basic translucent blurs on Windows 10, it suffers from severe drag latency, lacks Windows 11 host backdrop fidelity, produces dirty borders when animated, cannot host complex custom multi-pass effect graphs, and is unmaintained by Microsoft.

### 2.3 Rejected Alternative: DWM System Backdrop Attribute (`DWMWA_SYSTEMBACKDROP_TYPE`)
* **Mechanism**: Windows 11 22H2+ attribute `DWMWA_SYSTEMBACKDROP_TYPE (38)` with `DWMSBT_TRANSIENTWINDOW (3)` (Acrylic).
* **Why Rejected**: While `DwmSetWindowAttribute(hwnd, 38, &type, sizeof(type))` succeeds (`S_OK`), it only paints an OS-controlled backdrop behind non-client frames or standard XAML windows. In a pure Win32 GDI application, painting to the client area with standard GDI blits immediately covers the DWM backdrop with an opaque bitmap. It does not provide access to the composition visual tree or permit fine-grained surface layering (e.g. separating the body wash from the footer ribbon).

### 2.4 Rejected Alternative: WinUI 3 `AcrylicBrush` / Windows App SDK
* **Mechanism**: High-level XAML `AcrylicBrush` from `Microsoft.UI.Xaml.Media`.
* **Why Rejected**: Violates Idle Dimmer's core invariant: **Zero Runtime Overhead (0% CPU at idle, minimal memory, no framework runtimes)**. WinUI 3 requires the Windows App SDK runtime, MSIX/sparse packaging, C++/WinRT projection scaffolding, and background worker threads that wake the CPU periodically, defeating the entire purpose of an energy-conservation utility.

### 2.5 The Production Architecture: Unpackaged `Windows.UI.Composition` via Raw WinRT ABI
Idle Dimmer implements the exact composition effect graph that WinUI 3 uses internally, but communicates directly with the Windows Compositor via low-level COM virtual function tables (`NativeBackdrop.cpp`, `NativeCompositionAbi.h`).

#### The DispatcherQueue Breakthrough
Historically, developers believed that `Windows.UI.Composition.Compositor` required a UWP package identity, because calling `RoActivateInstance(L"Windows.UI.Composition.Compositor")` from an unpackaged Win32 process returned `E_ACCESSDENIED` or `RO_E_CLOSED`.
* **The Root Cause**: The Windows Composition engine requires an active `DispatcherQueue` on the calling thread to marshal cross-process visual updates.
* **The Fix**: Dynamically loading `CoreMessaging.dll` and calling `CreateDispatcherQueueController` on an interactive desktop STA thread (`WinSta0\Default`) *before* activating the Compositor allows unpackaged Win32 applications to acquire an `ICompositor` with `S_OK`:

```cpp
// 1. Initialize Single-Threaded WinRT Apartment
RoInitialize(RO_INIT_SINGLETHREADED);

// 2. Create DispatcherQueueController from CoreMessaging.dll
HMODULE core = LoadLibraryW(L"CoreMessaging.dll");
struct Options { DWORD size; int thread; int apartment; };
using CreateQueue = HRESULT(WINAPI*)(Options, IDispatcherQueueController**);
auto create = (CreateQueue)GetProcAddress(core, "CreateDispatcherQueueController");
create({sizeof(Options), 2 /* DQTYPE_THREAD_CURRENT */, 2 /* DQTAT_COM_STA */}, queue.out());

// 3. Activate Compositor successfully without package identity
String cls(L"Windows.UI.Composition.Compositor");
RoActivateInstance(cls.value, instance.out());
```

---

## 3. Tint Color, Opacity & The WinUI Blend Graph

The acrylic material is not a simple blurred color overlay; it is a multi-pass photometric composition specified by Microsoft in `AcrylicBrush.cpp` (`microsoft-ui-xaml`).

### 3.1 The WinUI 3 Acrylic Effect Graph

```text
[ Desktop Content behind Window ]
                │
                ▼
  [ DWM HostBackdrop (Gaussian Blur ~30px) ]
                │
                ▼
  [ Luminosity Blend (Mode: Color) ] ◄── LuminosityColor (RGB: tint, Alpha: TintLuminosityOpacity)
                │
                ▼
  [ Color Blend (Mode: Luminosity) ] ◄── TintColor (RGB: tint, Alpha: TintOpacity)
                │
                ▼
  [ Composite (SourceOver) ] ◄── 256×256 Tiled Noise Texture (Opacity: 0.02)
                │
                ▼
  [ Acrylic Material Output ]
```

### 3.2 The Swapped Blend Modes Bug in the Windows SDK
When constructing the Direct2D blend effect nodes (`CLSID_D2D1Blend`), Microsoft's internal `AcrylicBrush.cpp` wrapper contains inverted enum mappings between Direct2D and Windows Composition:
* To perform a **Luminosity Blend**, one must pass `D2D1_BLEND_MODE_COLOR (14)`:
  ```cpp
  luminosity->Property(0, values->CreateUInt32(D2D1_BLEND_MODE_COLOR)); // Actually applies Luminosity!
  ```
* To perform a **Color Blend**, one must pass `D2D1_BLEND_MODE_LUMINOSITY (15)`:
  ```cpp
  color->Property(0, values->CreateUInt32(D2D1_BLEND_MODE_LUMINOSITY)); // Actually applies Color!
  ```

### 3.3 Color Derivation: Base Preset vs Default Preset
Idle Dimmer implements the official **Base** preset (used by system flyouts and Quick Settings), rather than the thinner **Default** in-app preset:

* **Dark Theme (Base)**:
  - Base Tint: `#202020` (RGB: `32, 32, 32` $\rightarrow$ `0.1255f`)
  - `TintColor` = `[0.1255f, 0.1255f, 0.1255f, 0.50f]` (`TintOpacity = 0.50`)
  - `LuminosityColor` = `[0.1255f, 0.1255f, 0.1255f, 0.96f]` (`TintLuminosityOpacity = 0.96`)
* **Light Theme (Base)**:
  - Base Tint: `#F3F3F3` (RGB: `243, 243, 243` $\rightarrow$ `0.9529f`)
  - `TintColor` = `[0.9529f, 0.9529f, 0.9529f, 0.00f]` (`TintOpacity = 0.00`)
  - `LuminosityColor` = `[0.9529f, 0.9529f, 0.9529f, 0.90f]` (`TintLuminosityOpacity = 0.90`)

#### Function of Each Layer
1. **Luminosity Blend**: Fixes the surface lightness to ~0.126 (for dark theme) while preserving the hue and saturation of the blurred desktop.
2. **Color Blend**: With a neutral tint (`#202020`, saturation = 0), this desaturates the wallpaper by `TintOpacity` (50%). A vivid red wallpaper becomes a refined, muted warm dark grey rather than an overwhelming red panel.
3. **Noise Layer**: Microsoft's 256×256 grayscale grain PNG (`icons/acrylic-noise.png`, embedded in `AcrylicNoiseData.h`) is tiled across the panel with `D2D1_BORDER_EDGE_MODE_WRAP` at 1:1 pixel scale (`CompositionStretch.None`) with $0.02$ opacity. This adds vital dither and provides a measured **+1.9 luma lift** to dark surfaces.

### 3.4 Surface Separation: Upper Body Wash vs Bare Footer Dock
A crucial discovery from forensic pixel sampling of Windows 11 Quick Settings is that **the flyout is not a uniform acrylic plate**:
* **The Footer Ribbon**: Sits on **bare acrylic** with no color lift.
* **The Upper Panel Body**: Has a subtle white translucent wash (`acrylicBodyWash = rgba(255, 255, 255, 9)` / 9/255 = ~3.5%) drawn over the material up to `FooterDividerY`.
* **The Seam**: Separated by a dark translucent divider (`footerDivider = rgba(0, 0, 0, 26)` / 26/255 = ~10% black), rather than a light rule.

```text
┌────────────────────────────────────────────────────────┐
│  Upper Body: Bare Acrylic + acrylicBodyWash (3.5% W)   │
│  [Tiles, Sliders, Cards rendered in GDI overlay]       │
├────────────────────────────────────────────────────────┤ ◄── footerDivider (10% Black)
│  Footer Ribbon: Pure Bare Acrylic                      │
│  [Display / Dim Now / Exit Buttons]                    │
└────────────────────────────────────────────────────────┘
```

---

## 4. Background Application: Per-Window Composition & GDI Dual-Rendering

Idle Dimmer applies the acrylic blur **per-window** at the compositor level, while allowing standard Win32 GDI code to draw all controls with full alpha transparency and subpixel font antialiasing.

### 4.1 Visual Tree Structure

```text
DesktopWindowTarget (HWND)
    │
    └── Root Visual: backgroundVisual (ISpriteVisual, Size: Width × Height)
            │  Brush: materialBrush (HostBackdrop + D2D Acrylic Effect Graph)
            │
            └── Children Collection
                    │
                    └── controlsVisual (ISpriteVisual, Size: Width × Height)
                            Brush: controlsBrush (Samples DXGI Composition SwapChain)
```

1. `backgroundVisual` covers the entire client rect and draws the live blurred desktop + tint + noise.
2. `controlsVisual` sits directly on top of `backgroundVisual` and displays an uploaded 32-bpp premultiplied BGRA texture (`DXGI_FORMAT_B8G8R8A8_UNORM`, `DXGI_ALPHA_MODE_PREMULTIPLIED`).
3. Where no controls exist, the texture has $\alpha = 0$, rendering it 100% transparent and letting the acrylic show through.

### 4.2 The Dual-Rendering GDI Alpha Recovery Algorithm (`PaintPanelOverlay`)
Standard Win32 GDI (`user32`/`gdi32`) cannot output per-pixel alpha channels. `TextOut`, `ExtTextOut`, and GDI pens write binary color values without writing alpha bytes ($A = 0$).

To solve this without adopting Direct2D or external graphics libraries, Idle Dimmer invented the **Dual-Rendering Coverage Extraction** technique in `Flyout.cpp` (`PaintPanelOverlay`):

```cpp
// 1. Create two identical 32-bpp memory DIBs
HBITMAP blackBmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&blackPixels, nullptr, 0);
HBITMAP whiteBmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&whitePixels, nullptr, 0);

// 2. Initialize backgrounds: one pure black (0x000000), one pure white (0xFFFFFF)
// 3. Paint identical UI controls to both DCs using standard GDI
PaintPanel(dc, w, h, state, dpi, blackBase);
PaintPanel(dc, w, h, state, dpi, whiteBase);

// 4. Per-pixel alpha and color reconstruction:
for (size_t i = 0; i < pixelCount; i++) {
    BYTE* b = blackPixels + i * 4; // B, G, R, A
    BYTE* w = whitePixels + i * 4;

    // Difference represents background bleed-through
    int maxDiff = max({ w[0] - b[0], w[1] - b[1], w[2] - b[2] });
    BYTE alpha = (BYTE)(255 - maxDiff);

    // Clamp and premultiply
    b[0] = min(b[0], alpha);
    b[1] = min(b[1], alpha);
    b[2] = min(b[2], alpha);
    b[3] = alpha; // Recovered per-pixel alpha channel!
}
```

* **Outcome**: Empty panel regions yield `w = 255, b = 0` $\rightarrow$ `diff = 255` $\rightarrow$ `alpha = 0` (completely transparent). Text and vector glyph anti-aliased fringes automatically yield accurate intermediate alpha values (e.g. $\alpha = 142$), allowing crisp GDI grayscale font smoothing directly over the live acrylic backdrop.

---

## 5. Dependencies, Packages & Native Interop Signatures

### 5.1 Package Dependencies
* **NuGet Packages**: **NONE.** (Zero packages).
* **Framework Runtimes**: **NONE.** No .NET, WinUI, C++/WinRT, or CRT exception machinery (`-fno-exceptions -fno-rtti`).

### 5.2 Native Windows OS DLLs
The application links or dynamically resolves functions from standard Windows OS DLLs:
1. `CoreMessaging.dll`: Provides `CreateDispatcherQueueController`.
2. `dwmapi.dll`: Provides `DwmSetWindowAttribute`.
3. `dcomp.dll`: Provides `DCompositionWaitForCompositorClock`.
4. `d3d11.dll`: Provides `D3D11CreateDevice` (WARP driver `D3D_DRIVER_TYPE_WARP`).
5. `dxgi.dll`: Provides `CreateDXGIFactory2` and composition swap chains.
6. `windowscodecs.dll`: Provides WIC (`IWICImagingFactory`) to decode the embedded PNG noise asset.
7. `ole32.dll` / `combase.dll`: Provides `RoInitialize`, `RoActivateInstance`, `RoGetActivationFactory`.

### 5.3 Complete C# P/Invoke & COM Interface Signatures
For developers replicating this architecture in C# / .NET without heavyweight WinUI runtimes, the complete P/Invoke and COM vtable declarations are provided below:

```csharp
using System;
using System.Runtime.InteropServices;

public static class NativeAcrylicInterop
{
    // --- DWM API ---
    public enum DWMWINDOWATTRIBUTE : uint
    {
        DWMWA_TRANSITIONS_FORCEDISABLED = 3,
        DWMWA_CLOAK = 13,
        DWMWA_USE_HOSTBACKDROPBRUSH = 17,
        DWMWA_SYSTEMBACKDROP_TYPE = 38
    }

    [DllImport("dwmapi.dll", ExactSpelling = true)]
    public static extern int DwmSetWindowAttribute(
        IntPtr hwnd,
        DWMWINDOWATTRIBUTE dwAttribute,
        ref int pvAttribute,
        uint cbAttribute);

    // --- CoreMessaging / DispatcherQueue ---
    public struct DispatcherQueueOptions
    {
        public int dwSize;
        public int threadType;     // 2 = DQTYPE_THREAD_CURRENT
        public int apartmentType;  // 2 = DQTAT_COM_STA
    }

    [DllImport("CoreMessaging.dll", ExactSpelling = true)]
    public static extern int CreateDispatcherQueueController(
        DispatcherQueueOptions options,
        out IntPtr dispatcherQueueController);

    // --- WinRT RoAPI ---
    [DllImport("api-ms-win-core-winrt-l1-1-0.dll", ExactSpelling = true)]
    public static extern int RoInitialize(int initType); // 0 = SingleThreaded

    [DllImport("api-ms-win-core-winrt-l1-1-0.dll", ExactSpelling = true)]
    public static extern int RoActivateInstance(IntPtr hstringRuntimeClass, out IntPtr instance);

    // --- DComposition Clock Pacing ---
    [DllImport("dcomp.dll", ExactSpelling = true)]
    public static extern uint DCompositionWaitForCompositorClock(
        uint count,
        [MarshalAs(UnmanagedType.LPArray, SizeParamIndex = 0)] IntPtr[] handles,
        uint timeoutMs);

    // --- COM Interfaces ---
    [ComImport]
    [Guid("29e691fa-4567-4dca-b319-d0f207eb6807")]
    [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    public interface ICompositorDesktopInterop
    {
        int CreateDesktopWindowTarget(IntPtr hwnd, [MarshalAs(UnmanagedType.Bool)] bool isTopmost, out IntPtr target);
    }

    [ComImport]
    [Guid("c9dd8ef0-6eb1-4e3c-a658-675d9c64d4ab")]
    [InterfaceType(ComInterfaceType.InterfaceIsIInspectable)]
    public interface ICompositor3
    {
        int CreateHostBackdropBrush(out IntPtr backdropBrush);
    }

    [ComImport]
    [Guid("2fc57384-a068-44d7-a331-30982fcf7177")]
    [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    public interface IGraphicsEffectD2D1Interop
    {
        int GetEffectId(out Guid id);
        int GetNamedPropertyMapping([MarshalAs(UnmanagedType.LPWStr)] string name, out uint index, out int type);
        int GetPropertyCount(out uint count);
        int GetProperty(uint index, out IntPtr value);
        int GetSource(uint index, out IntPtr source);
        int GetSourceCount(out uint count);
    }
}
```

---

## 6. Engineering Methodology & Historical Evolution

The development of Idle Dimmer's acrylic material followed a strict empirical trajectory governed by the project's **Anti-Complexity Theater** and **Ground Truth Primacy** rules.

### Phase 1: Exploration of DWM Attributes (`tools/check-dwm.cpp`)
* Probed `DWMWA_SYSTEMBACKDROP_TYPE (38)` and `WCA_ACCENT_POLICY (19)`.
* Discovered that DWM attributes 33 and 38 are write-only (calling `DwmGetWindowAttribute` returns `E_INVALIDARG`).
* Observed that native GDI painting blits over system backdrops unless `WS_EX_NOREDIRECTIONBITMAP` and DirectComposition are employed.

### Phase 2: The Software Acrylic Pipeline (`Acrylic.cpp`) & The 4 Rejections
Before cracking native composition, an elaborate software pipeline was constructed:
1. `BitBlt` captured the desktop DC behind the window rect.
2. Downscaled by 1/4 and performed three box blur passes (radius 26) as a Gaussian approximation.
3. Boosted saturation by $1.25\times$, applied white exclusion blend ($26/255$), applied Luminosity & Color blends, and dithered with synthetic noise.
4. **Why It Failed**:
   - **Capture Smear**: The open window had to be excluded from screen capture via `SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE)`. This triggered Windows' DRM flag, causing Snipping Tool and Game Bar to fail with *"A protected app is preventing desktop capture"*.
   - **CPU Consumption**: Live capture ran at 11 FPS on a dedicated thread, consuming ~4.2% CPU and stalling the UI thread with a 16.7 ms composition wait per frame.
   - **User Rejections**: The user rejected four successive builds as *"kilometers apart, almost like we lost the blur coloring"* and *"no, tragic"*.

### Phase 3: The Native Composition Breakthrough
* Tested `Windows.UI.Composition` with `CreateDispatcherQueueController` on `WinSta0\Default`.
* Immediate success: `S_OK` returned without UWP packaging or app identity.
* Adopted WARP driver (`D3D_DRIVER_TYPE_WARP`) for GPU texture uploads, cutting request-to-uncloak latency from 115–192 ms down to 33–38 ms.

### Phase 4: Forensic Calibration of the Ribbon Seam
* The user provided cropped screenshots of native Windows 11 Quick Settings alongside Idle Dimmer.
* Pixel analysis revealed that Windows had an upper surface of RGB `(33, 55, 56)` over a footer of `(25, 48, 49)` with a divider at `(22, 42, 43)`.
* By applying least-squares regression across RGB channels, the team derived:
  - An upper surface white film of `alpha = 9/255` (`acrylicBodyWash`).
  - A seam shadow of `alpha = 26/255` black (`footerDivider`).
  - A pure bare acrylic footer dock.

### Phase 5: Smooth Entrance Motion Paced by Compositor Clock
* The flyout entrance moves the **entire HWND** (carrying DWM drop shadows and rounded corners) out from behind the Windows taskbar (`hWndInsertAfter = taskbarWnd`).
* Uses Windows Animation Manager (`IUIAnimationManager`) with `CreateAccelerateDecelerateTransition`.
* Paced by `DCompositionWaitForCompositorClock` from `dcomp.dll`, achieving steady 16.6 ms hardware-synchronized presentation frames without polling at rest.
* **Outcome**: USER-CONFIRMED on 2026-11-03 as **"butter smooth"**.

---

## 7. Visual Styling & Design Token Matrix

### 7.1 Dark Palette Specification
```cpp
Palette darkPalette = {
    RGBc(0x2C, 0x2C, 0x2C),         // base (fallback)
    RGBc(0xFF, 0xFF, 0xFF, 15),     // tileOff: ControlFillColorDefault (#0FFFFFFF)
    RGBc(0xFF, 0xFF, 0xFF, 21),     // tileHover: ControlFillColorSecondary (~8% white)
    RGBc(0xFF, 0xFF, 0xFF, 23),     // tileBorder: ControlStrokeColorDefault (~9% white)
    RGBc(0xFF, 0xFF, 0xFF, 15),     // tileBorderBottom: Elevation shadow (~6% white)
    RGBc(0xFF, 0xFF, 0xFF, 56),     // tileActiveBorder: On-accent top highlight (~22% white)
    RGBc(0x00, 0x00, 0x00, 52),     // tileActiveBorderBottom: On-accent bottom shadow (~20% black)
    RGBc(0xFF, 0xFF, 0xFF, 21),     // divider: ~8% white rule
    RGBc(0xFF, 0xFF, 0xFF),         // text: 100% white
    RGBc(0xFF, 0xFF, 0xFF, 200),    // textDim: Secondary label
    accent,                         // thumb: Live Windows accent (AccentPalette[1])
    RGBc(0xFF, 0xFF, 0xFF, 71),     // track: ~28% white slider track
    RGBc(0xFF, 0xFF, 0xFF, 128),    // tick: 50% white slider ticks
    Color{ 41, accent.r, accent.g, accent.b }, // pillBg: 16% accent wash
    accent,                         // pillText: Accent text
    onAccent,                       // onAccent: Contrasting text on active tile
    RGBc(0x22, 0x22, 0x22),         // dock: Fallback footer plate
    RGBc(0xFF, 0xFF, 0xFF, 13),     // cardFill: CardBackgroundFillColorDefault (5% white film)
    RGBc(0x00, 0x00, 0x00, 25),     // cardEdge: CardStrokeColorDefault (10% black edge)
    RGBc(0xFF, 0xFF, 0xFF, 9),      // acrylicBodyWash: 3.5% white body lift
    RGBc(0x00, 0x00, 0x00, 26),     // footerDivider: 10% black footer seam
};
```

### 7.2 Light Palette Specification
```cpp
Palette lightPalette = {
    RGBc(0xF3, 0xF3, 0xF3),         // base (fallback)
    RGBc(0xFF, 0xFF, 0xFF, 179),    // tileOff: ControlFillColorDefault (#B3FFFFFF, 70% white)
    RGBc(0xF9, 0xF9, 0xF9, 128),    // tileHover: ControlFillColorSecondary (#80F9F9F9)
    RGBc(0x00, 0x00, 0x00, 15),     // tileBorder: ControlStrokeColorDefault (6% black)
    RGBc(0x00, 0x00, 0x00, 41),     // tileBorderBottom: Elevation shadow (16% black)
    RGBc(0xFF, 0xFF, 0xFF, 20),     // tileActiveBorder: On-accent top highlight (~8% white)
    RGBc(0x00, 0x00, 0x00, 48),     // tileActiveBorderBottom: On-accent bottom shadow (~19% black)
    RGBc(0x00, 0x00, 0x00, 21),     // divider: ~8% black rule
    RGBc(0x00, 0x00, 0x00),         // text: 100% black
    RGBc(0x00, 0x00, 0x00, 154),    // textDim: Secondary label
    accent,                         // thumb: Live Windows accent (AccentPalette[1])
    RGBc(0x00, 0x00, 0x00, 57),     // track: ~22% black slider track
    RGBc(0x00, 0x00, 0x00, 128),    // tick: 50% black slider ticks
    Color{ 26, accent.r, accent.g, accent.b }, // pillBg: 10% accent wash
    accent,                         // pillText: Accent text
    onAccent,                       // onAccent: Contrasting text on active tile
    RGBc(0xF9, 0xF9, 0xF9),         // dock: Fallback footer plate
    RGBc(0xFF, 0xFF, 0xFF, 179),    // cardFill: CardBackgroundFillColorDefault (70% white film)
    RGBc(0x00, 0x00, 0x00, 15),     // cardEdge: CardStrokeColorDefault (6% black edge)
    RGBc(0x00, 0x00, 0x00, 0),      // acrylicBodyWash: No light-theme wash
    RGBc(0x00, 0x00, 0x00, 21),     // footerDivider: Standard light-theme divider
};
```
