/*----------------------------------------------------------------------------/
  Lovyan GFX - Graphics library for embedded devices.

Original Source:
 https://github.com/lovyan03/LovyanGFX/

Licence:
 [FreeBSD](https://github.com/lovyan03/LovyanGFX/blob/master/license.txt)

Author:
 [lovyan03](https://twitter.com/lovyan03)

Contributors:
 [ciniml](https://github.com/ciniml)
 [mongonta0716](https://github.com/mongonta0716)
 [tobozo](https://github.com/tobozo)
/----------------------------------------------------------------------------*/
#ifndef LGFX_V1_IMPLEMENTATION
#error "common.inl is part of lgfx_v1.cpp and is not meant to be included on its own"
#endif
#if defined (ESP_PLATFORM)
#include <sdkconfig.h>

#include "common.hpp"

#include <algorithm>
#include <atomic>
#include <string.h>
#include <math.h>
#include <type_traits>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#if __has_include(<driver/i2c_master.h>)
 #include <driver/i2c_master.h>
#else
 #include <driver/i2c.h>
#endif
#include <driver/spi_common.h>
#include <driver/spi_master.h>
#include <driver/rtc_io.h>
#if !LGFX_GPIO_RTC_INDEPENDENT
 #if __has_include(<hal/rtc_io_periph.h>)
  #include <hal/rtc_io_periph.h>
 #elif __has_include(<soc/rtc_io_periph.h>)
  #include <soc/rtc_io_periph.h>
 #else
  #include <soc/rtc_periph.h>
 #endif
 // Internal SDK symbol present in IDF v3.3 through v6.1; share rtc_io.c's lock
 // so restoring one pad cannot overwrite another pad's concurrent RTC update.
 extern "C" portMUX_TYPE rtc_spinlock;
#endif
#include <soc/rtc.h>
#include <soc/soc.h>
#if __has_include(<soc/hp_sys_clkrst_reg.h>)
 #include <soc/hp_sys_clkrst_reg.h>
#endif
#if __has_include(<soc/pcr_reg.h>)
 #include <soc/pcr_reg.h>
#endif
#if __has_include(<esp_clk_tree.h>) && __has_include(<soc/clk_tree_defs.h>)
 #include <esp_clk_tree.h>
 #include <soc/clk_tree_defs.h>
 #define LGFX_HAS_ESP_CLK_TREE
#endif
#include <soc/i2c_reg.h>
#include <soc/i2c_struct.h>
// Where no lock is needed, still declare the variable PERIPH_RCC_ATOMIC() provides: the *_ll_* macros inside the block refer to it.
#define LGFX_RCC_NO_ATOMIC() for (int _rc_cnt = 1, __DECLARE_RCC_ATOMIC_ENV; _rc_cnt; _rc_cnt--)
#if (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 3, 0))
 #if __has_include(<hal/i2c_ll.h>)
  #include <hal/i2c_ll.h>
  #if defined ( i2c_ll_reset_register ) || (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0))
   #if SOC_PERIPH_CLK_CTRL_SHARED
    #define I2C_CLOCK_SRC_ATOMIC() PERIPH_RCC_ATOMIC()
   #else
    #define I2C_CLOCK_SRC_ATOMIC() LGFX_RCC_NO_ATOMIC()
   #endif
   #if !SOC_RCC_IS_INDEPENDENT
    #define I2C_RCC_ATOMIC() PERIPH_RCC_ATOMIC()
   #else
    #define I2C_RCC_ATOMIC() LGFX_RCC_NO_ATOMIC()
   #endif
  #endif
 #endif

 #if __has_include(<soc/syscon_reg.h>)
  #include <soc/syscon_reg.h>
 #endif
#else
 #if __has_include(<soc/syscon_reg.h>)   // apb_ctrl_reg.h is the deprecated alias of syscon_reg.h (#warning in IDF 5.x)
  #include <soc/syscon_reg.h>
 #elif __has_include (<soc/apb_ctrl_reg.h>)
  #include <soc/apb_ctrl_reg.h>
 #endif
#endif

#include <soc/efuse_reg.h>

#include <esp_log.h>

#if __has_include (<soc/soc_caps.h>)
#include <soc/soc_caps.h>
#endif

#if __has_include (<esp_private/periph_ctrl.h>)
 #pragma GCC diagnostic push
 #if defined(__GNUC__) && !defined(__clang__)
  #pragma GCC diagnostic ignored "-Wliteral-suffix"
 #endif
 #include <esp_private/periph_ctrl.h>
 #pragma GCC diagnostic pop
#else
 #include <driver/periph_ctrl.h>
#endif

#if __has_include(<esp_arduino_version.h>)
 #include <esp_arduino_version.h>
#endif

// Define LP-I2C availability before the GPIO helpers: board detection may
// reclaim an LP-owned pad without entering the I2C implementation below.
#if defined ( SOC_LP_I2C_NUM ) && ( SOC_LP_I2C_NUM > 0 ) && __has_include ( <driver/i2c_master.h> ) \
 && defined ( ESP_IDF_VERSION_VAL ) && ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0)
 #define LGFX_LP_I2C_NUM SOC_LP_I2C_NUM
#else
 #define LGFX_LP_I2C_NUM 0
#endif

#if __has_include(<esp_idf_version.h>)
 #include <esp_idf_version.h>
#endif
#include <initializer_list>

// Some ESP-IDF gpio_ll.h versions (e.g. ESP32-C5 in IDF 5.5) leave struct members out of an initializer,
// which C++ reports under -Wextra. Keep that warning out of user builds.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 10
 #pragma GCC diagnostic ignored "-Wvolatile"
#endif
#if __has_include(<esp_private/gpio.h>)
 #include <esp_private/gpio.h>
#endif

#if __has_include(<hal/gpio_ll.h>)
 #include <hal/gpio_ll.h>
#endif

#if __has_include(<esp_rom_gpio.h>)
 #include <esp_rom_gpio.h>
#endif
#pragma GCC diagnostic pop

#if defined (ESP_IDF_VERSION_VAL)
 #if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
  #pragma GCC diagnostic push
  #pragma GCC diagnostic ignored "-Wmissing-field-initializers"
  #include <hal/gpio_hal.h>
  #pragma GCC diagnostic pop
 #endif
 #if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(3, 4, 0)

  #if defined (ESP_ARDUINO_VERSION_VAL)
   #if ESP_ARDUINO_VERSION < ESP_ARDUINO_VERSION_VAL(2, 0, 3)
     #define LGFX_EFUSE_WORKAROUND
   #endif
  #else
   #if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(4, 4, 0)
    #define LGFX_EFUSE_WORKAROUND
   #endif
  #endif

  #if defined ( LGFX_EFUSE_WORKAROUND )
// include <esp_efuse.h> でエラーが出るバージョンが存在するため、エラー回避用の記述を行ってからincludeする。;
   #define _ROM_SECURE_BOOT_H_
   #define MAX_KEY_DIGESTS 3
   struct ets_secure_boot_key_digests
   {
     const void *key_digests[MAX_KEY_DIGESTS];
     bool allow_key_revoke;
   };
   typedef struct ets_secure_boot_key_digests ets_secure_boot_key_digests_t;
  #endif
  #include <esp_efuse.h>
  #define USE_ESP_EFUSE_GET_PKG_VER
 #endif
#endif

#if __has_include(<soc/i2c_periph.h>)
 #include <soc/i2c_periph.h>
#endif
// lp_gpio_connect_*_signal(): routing an LP I2C port through the LP GPIO matrix (ESP32-P4)
#if defined ( SOC_LP_GPIO_MATRIX_SUPPORTED ) && SOC_LP_GPIO_MATRIX_SUPPORTED && __has_include(<driver/lp_io.h>)
 #include <driver/lp_io.h>
 #define LGFX_LP_GPIO_MATRIX 1
#endif

#if defined (SOC_GDMA_SUPPORTED)  // for C3/S3
 #if __has_include(<hal/gdma_ll.h>)
  #pragma GCC diagnostic push
  #if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 10
   #pragma GCC diagnostic ignored "-Wvolatile"
  #endif
  #include <hal/gdma_ll.h>
  #pragma GCC diagnostic pop
 #endif
 #if __has_include(<soc/gdma_reg.h>)
  #include <soc/gdma_reg.h>
 #elif __has_include(<soc/axi_dma_reg.h>) // ESP32P4
  #include <soc/axi_dma_reg.h>
 #elif __has_include(<soc/ahb_dma_reg.h>) // ESP32C61
  #include <soc/ahb_dma_reg.h>
 #endif
 #if __has_include(<soc/gdma_struct.h>)
  #include <soc/gdma_struct.h>
 #elif __has_include(<soc/axi_dma_struct.h>) // ESP32P4
  #include <soc/axi_dma_struct.h>
 #elif __has_include(<soc/ahb_dma_struct.h>) // ESP32C61
  #include <soc/ahb_dma_struct.h>
 #endif
 // レジスタに異なる定義名がついているため、ここで統一;
 #if defined AXI_DMA_OUT_PERI_SEL_CH0_REG
  #define DMA_OUT_PERI_SEL_CH0_REG  AXI_DMA_OUT_PERI_SEL_CH0_REG
  #define DMA_IN_PERI_SEL_CH0_REG  AXI_DMA_IN_PERI_SEL_CH0_REG
 #elif defined AHB_DMA_OUT_PERI_SEL_CH0_REG
  #define DMA_OUT_PERI_SEL_CH0_REG  AHB_DMA_OUT_PERI_SEL_CH0_REG
  #define DMA_IN_PERI_SEL_CH0_REG  AHB_DMA_IN_PERI_SEL_CH0_REG
  #define DMA_PERI_OUT_SEL_CH0_M  AHB_DMA_PERI_OUT_SEL_CH0_M
  #define DMA_PERI_IN_SEL_CH0_M  AHB_DMA_PERI_IN_SEL_CH0_M
  #define SIZE_OF_DMA_CH (sizeof(AHB_DMA.channel[0]))
 #else
  #if __has_include(<soc/gdma_struct.h>)
   #if !defined (DMA_OUT_PERI_SEL_CH0_REG)
    #define DMA_OUT_PERI_SEL_CH0_REG  GDMA_OUT_PERI_SEL_CH0_REG
    #define DMA_IN_PERI_SEL_CH0_REG  GDMA_IN_PERI_SEL_CH0_REG
    #define DMA_PERI_OUT_SEL_CH0_M  GDMA_PERI_OUT_SEL_CH0_M
    #define DMA_PERI_IN_SEL_CH0_M  GDMA_PERI_IN_SEL_CH0_M
   #endif
  #endif
  #define SIZE_OF_DMA_CH (sizeof(GDMA.channel[0]))
 #endif

 #if !defined (SOC_GDMA_PAIRS_PER_GROUP_MAX)
  #if defined (SOC_GDMA_PAIRS_PER_GROUP)
   #define SOC_GDMA_PAIRS_PER_GROUP_MAX SOC_GDMA_PAIRS_PER_GROUP
  #elif defined (GDMA_LL_PAIRS_PER_INST)
   #define SOC_GDMA_PAIRS_PER_GROUP_MAX GDMA_LL_PAIRS_PER_INST
  #else
   #define SOC_GDMA_PAIRS_PER_GROUP_MAX 5
  #endif
 #endif
#endif

// GPIO_PIN_MUX_REG[] is declared extern in gpio_periph.h.
// ESP-IDF stopped providing the definition on chips with contiguous IO_MUX
// layout (ESP32-C5 etc.). Weak-link + fallback computation keeps this
// generic: no per-chip list to maintain when a new chip ships.
#include <soc/io_mux_reg.h>
extern "C" const uint32_t GPIO_PIN_MUX_REG[] __attribute__((weak));
static uint32_t _lgfx_io_mux_reg(size_t pin)
{
  return GPIO_PIN_MUX_REG ? GPIO_PIN_MUX_REG[pin] : (IO_MUX_GPIO0_REG + static_cast<uint32_t>(pin) * 4u);
}

namespace lgfx
{
 inline namespace v1
 {
//----------------------------------------------------------------------------
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Warray-bounds"
  // Register access helpers shared with the other esp32*/ implementation files (this file is included first).
  static __attribute__ ((always_inline)) inline void writereg(uint32_t addr, uint32_t value) { *(volatile uint32_t*)addr = value; }
  static __attribute__ ((always_inline)) inline volatile uint32_t* reg(uint32_t addr) { return (volatile uint32_t *)ETS_UNCACHED_ADDR(addr); }

  // The SPI data registers (W0..W15) only take 32-bit accesses: an 8- or 16-bit store does not keep the other bytes
  // of the word, and an 8- or 16-bit load was observed to read 0 on ESP32-S3. memcpy() may copy the tail, or all of
  // a copy with a misaligned pointer, byte by byte (it depends on the libc build, e.g.
  // CONFIG_LIBC_OPTIMIZED_MISALIGNED_ACCESS), and on RISC-V chips it may use a misaligned load, which faults on the
  // registers. These helpers are used instead.
  // The register side stays volatile so the compiler cannot turn the loops back into a memcpy() call.
  typedef uint32_t __attribute__((__may_alias__)) wreg_word_t;

  // Copy `words` 32-bit words from a 4-byte aligned source.
  __attribute__((always_inline)) static inline void wreg_write_words(volatile uint32_t* dst, const wreg_word_t* src, size_t words)
  {
    for (; words >= 4; words -= 4, dst += 4, src += 4)
    {
      uint32_t a0 = src[0], a1 = src[1], a2 = src[2], a3 = src[3];
      // Keep the four loads ahead of the four stores (interleaved loads and register stores are slower).
      __asm__ __volatile__ ("" : "+r"(a0), "+r"(a1), "+r"(a2), "+r"(a3));
      dst[0] = a0; dst[1] = a1; dst[2] = a2; dst[3] = a3;
    }
    for (; words; --words) { *dst++ = *src++; }
  }

  // Copy `len` bytes from any source. The last word is padded with whatever follows in the source word; those bytes
  // are past the transfer length and are not sent. Only aligned words that hold at least one source byte are read.
  __attribute__((always_inline)) static inline void wreg_write_bytes(volatile uint32_t* dst, const void* src, size_t len)
  {
    size_t words = (len + 3) >> 2;
    uintptr_t s = (uintptr_t)src;
    auto sp = (const wreg_word_t*)(s & ~(uintptr_t)3);
    uint32_t sh = (s & 3) << 3;
    if (sh == 0) { wreg_write_words(dst, sp, words); return; }
    if (len == 0) { return; }
    auto last = (const wreg_word_t*)((s + len - 1) & ~(uintptr_t)3);
    uint32_t cur = *sp++;
    for (; sp <= last; ++sp)
    {
      uint32_t next = *sp;
      *dst++ = (cur >> sh) | (next << (32 - sh));
      cur = next;
      --words;
    }
    if (words) { *dst = cur >> sh; }
  }

  // Copy `len` bytes from the registers to a 4-byte aligned destination.
  __attribute__((always_inline)) static inline void wreg_read_aligned(uint32_t* dst, const volatile uint32_t* src, size_t len)
  {
    auto wp = (wreg_word_t*)dst;
    for (; len >= 16; len -= 16, wp += 4, src += 4)
    {
      uint32_t a0 = src[0], a1 = src[1], a2 = src[2], a3 = src[3];
      wp[0] = a0; wp[1] = a1; wp[2] = a2; wp[3] = a3;
    }
    for (; len >= 4; len -= 4) { *wp++ = *src++; }
    if (len) { uint32_t v = *src; memcpy(wp, &v, len); }
  }

  // Copy `len` (up to 64) bytes from the registers to any destination. Only the words that hold the `len` bytes are read.
  // A misaligned destination goes through an aligned buffer, which is faster than storing each word with memcpy().
  __attribute__((always_inline)) static inline void wreg_read_bytes(void* dst, const volatile uint32_t* src, size_t len)
  {
    if (((uintptr_t)dst & 3) == 0) { wreg_read_aligned((uint32_t*)dst, src, len); return; }
    uint32_t tmp[16];
    wreg_read_aligned(tmp, src, len);
    memcpy(dst, tmp, len);
  }
#pragma GCC diagnostic pop

  // ------- func_in_sel detect -------
  // func_sel/func_in_sel/in_sel: A type characteristic that detects the presence of members
  template <typename T, typename = void>
  struct has_func_sel : std::false_type {};

  template <typename T>
  struct has_func_sel<T, decltype(void(std::declval<T&>().func_sel))> : std::true_type {};

  template <typename T, typename = void>
  struct has_func_in_sel : std::false_type {};

  template <typename T>
  struct has_func_in_sel<T, decltype(void(std::declval<T&>().func_in_sel))> : std::true_type {};

  // func_sel exist
  template <typename T>
  static inline typename std::enable_if<has_func_sel<T>::value, uint32_t>::type
  get_gpio_func_in_sel(T& cfg) { return cfg.func_sel; }

  // func_sel does not exist, func_in_sel exist 
  template <typename T>
  static inline typename std::enable_if<!has_func_sel<T>::value && has_func_in_sel<T>::value, uint32_t>::type
  get_gpio_func_in_sel(T& cfg) { return cfg.func_in_sel; }
  
  // func_sel && func_in_sel does not exist  (use in_sel)
  template <typename T>
  static inline typename std::enable_if<!has_func_sel<T>::value && !has_func_in_sel<T>::value, uint32_t>::type
  get_gpio_func_in_sel(T& cfg) { return cfg.in_sel; }

  static int search_pin_number(int peripheral_sig)
  {
    uint32_t result = get_gpio_func_in_sel(GPIO.func_in_sel_cfg[peripheral_sig]);
    return (result < GPIO_NUM_MAX) ? result : -1;
  }

  // rtc_cpu_freq_config_t::div is a plain integer on most chips and a hal_utils_clk_div_t
  // (integer + fraction) where the root clock has a fractional divider; only the integer
  // part matters here, so the field type picks the overload.
  template <typename T>
  static inline auto rtc_clk_div_int(const T& div) -> decltype(div.integer) { return div.integer; }
  static inline uint32_t rtc_clk_div_int(uint32_t div) { return div; }

  uint32_t getApbFrequency(void)
  {
    rtc_cpu_freq_config_t conf;
    rtc_clk_cpu_freq_get_config(&conf);
    if (conf.freq_mhz >= 80){
      return 80 * 1000000;
    }
    return (conf.source_freq_mhz * 1000000) / rtc_clk_div_int(conf.div);
  }

  uint32_t getSpiClockFrequency(int spi_host)
  {
#if defined ( CONFIG_IDF_TARGET_ESP32 ) || defined ( CONFIG_IDF_TARGET_ESP32S2 ) \
 || !defined ( CONFIG_IDF_TARGET )
    (void)spi_host;
    return getApbFrequency();
#else
    const auto get_xtal_frequency = []() -> uint32_t
    {
      return static_cast<uint32_t>(rtc_clk_xtal_freq_get()) * 1000000u;
    };
#if defined ( CONFIG_IDF_TARGET_ESP32C5 ) || defined ( CONFIG_IDF_TARGET_ESP32C61 ) \
 || defined ( CONFIG_IDF_TARGET_ESP32C6 ) || defined ( CONFIG_IDF_TARGET_ESP32H2 ) \
 || defined ( CONFIG_IDF_TARGET_ESP32P4 )
    // RC_FAST is selectable as the SPI source only on these targets (unused-variable warning elsewhere).
    const auto get_rc_fast_frequency = []() -> uint32_t
    {
 #if defined ( LGFX_HAS_ESP_CLK_TREE ) && defined ( SOC_MOD_CLK_RC_FAST )
      uint32_t frequency = 0;
      if (ESP_OK == esp_clk_tree_src_get_freq_hz(SOC_MOD_CLK_RC_FAST
                   , ESP_CLK_TREE_SRC_FREQ_PRECISION_APPROX, &frequency) && frequency)
      {
        return frequency;
      }
 #endif
 #if defined ( SOC_CLK_RC_FAST_FREQ_APPROX )
      return SOC_CLK_RC_FAST_FREQ_APPROX;
 #else
      return 17500000u;
 #endif
    };
#endif

#if defined ( CONFIG_IDF_TARGET_ESP32S3 ) || defined ( CONFIG_IDF_TARGET_ESP32C2 ) \
 || defined ( CONFIG_IDF_TARGET_ESP32C3 )
    static_assert(SPI_MST_CLK_SEL_V == 1u, "SPI clock source selector must be one bit");
    // SPI_MST_CLK_SEL is a shifted mask in the older SPI register headers;
    // decode with the explicit value mask rather than VALUE_GET_FIELD.
    const uint32_t source_sel = (REG_READ(SPI_CLK_GATE_REG(spi_host + 1))
                               >> SPI_MST_CLK_SEL_S) & SPI_MST_CLK_SEL_V;
    if (source_sel == 0) { return get_xtal_frequency(); }
 #if defined ( CONFIG_IDF_TARGET_ESP32C2 )
    return 40000000u;
 #else
    return 80000000u; // PLL_F80M is independent of CPU/APB frequency scaling.
 #endif

#elif defined ( CONFIG_IDF_TARGET_ESP32C5 ) || defined ( CONFIG_IDF_TARGET_ESP32C61 )
    if (spi_host != SPI2_HOST) { return 160000000u; }
    const uint32_t clkm = REG_READ(PCR_SPI2_CLKM_CONF_REG);
    const uint32_t source_sel = VALUE_GET_FIELD(clkm, PCR_SPI2_CLKM_SEL);
    const uint32_t source_div = VALUE_GET_FIELD(clkm, PCR_SPI2_CLKM_DIV_NUM) + 1u;
    uint32_t source_hz;
    switch (source_sel)
    {
    case 0: source_hz = get_xtal_frequency(); break;
    case 1: source_hz = 160000000u; break;
    case 2: source_hz = get_rc_fast_frequency(); break;
#if defined ( CONFIG_IDF_TARGET_ESP32C5 )
    case 3: source_hz = 120000000u; break;
#endif
    default: source_hz = 160000000u; break; // Safe upper bound for an unknown source.
    }
    return source_hz / source_div;

#elif defined ( CONFIG_IDF_TARGET_ESP32C6 ) || defined ( CONFIG_IDF_TARGET_ESP32H2 )
    if (spi_host != SPI2_HOST)
    {
 #if defined ( CONFIG_IDF_TARGET_ESP32C6 )
      return 80000000u;
 #else
      return 48000000u;
 #endif
    }
    const uint32_t clkm = REG_READ(PCR_SPI2_CLKM_CONF_REG);
    const uint32_t source_sel = VALUE_GET_FIELD(clkm, PCR_SPI2_CLKM_SEL);
    switch (source_sel)
    {
    case 0: return get_xtal_frequency();
 #if defined ( CONFIG_IDF_TARGET_ESP32C6 )
    case 1: return 80000000u;
 #else
    case 1: return 48000000u;
 #endif
    case 2: return get_rc_fast_frequency();
    default:
 #if defined ( CONFIG_IDF_TARGET_ESP32C6 )
      return 80000000u; // Safe upper bound for an unknown source.
 #else
      return 48000000u; // Safe upper bound for an unknown source.
 #endif
    }

#elif defined ( CONFIG_IDF_TARGET_ESP32P4 )
    const uint32_t ctrl116 = REG_READ(HP_SYS_CLKRST_PERI_CLK_CTRL116_REG);
    uint32_t source_sel;
    uint32_t hs_div;
    uint32_t mst_div;
    if (spi_host == SPI2_HOST)
    {
      source_sel = VALUE_GET_FIELD(ctrl116, HP_SYS_CLKRST_REG_GPSPI2_CLK_SRC_SEL);
      hs_div = VALUE_GET_FIELD(ctrl116, HP_SYS_CLKRST_REG_GPSPI2_HS_CLK_DIV_NUM);
      mst_div = VALUE_GET_FIELD(ctrl116, HP_SYS_CLKRST_REG_GPSPI2_MST_CLK_DIV_NUM);
    }
    else if (spi_host == SPI3_HOST)
    {
      const uint32_t ctrl117 = REG_READ(HP_SYS_CLKRST_PERI_CLK_CTRL117_REG);
      source_sel = VALUE_GET_FIELD(ctrl116, HP_SYS_CLKRST_REG_GPSPI3_CLK_SRC_SEL);
      hs_div = VALUE_GET_FIELD(ctrl117, HP_SYS_CLKRST_REG_GPSPI3_HS_CLK_DIV_NUM);
      mst_div = VALUE_GET_FIELD(ctrl117, HP_SYS_CLKRST_REG_GPSPI3_MST_CLK_DIV_NUM);
    }
    else
    {
      return getApbFrequency();
    }

    uint32_t source_hz;
    switch (source_sel)
    {
    case 0: source_hz = get_xtal_frequency(); break;
    case 1: source_hz = get_rc_fast_frequency(); break;
    case 4: source_hz = 480000000u; break; // SPLL
    default: source_hz = 480000000u; break; // Safe upper bound for an unknown source.
    }
    return source_hz / (hs_div + 1) / (mst_div + 1);
#else
    (void)spi_host;
    (void)get_xtal_frequency;
    return getApbFrequency();
#endif
#endif
  }

  uint32_t FreqToClockDiv(uint32_t fapb, uint32_t hz)
  {
    if (fapb <= hz) return SPI_CLK_EQU_SYSCLK;
    uint32_t div_num = fapb / (1 + hz);
    uint32_t pre = std::min<uint32_t>(div_num / (SPI_CLKCNT_N_V + 1u), SPI_CLKDIV_PRE_V);
    div_num = std::min<uint32_t>(div_num / (pre+1), SPI_CLKCNT_N_V);
    return div_num << 12 | ((div_num-1)>>1) << 6 | div_num | pre << 18;
  }

  void calcClockDiv(uint32_t* div_a, uint32_t* div_b, uint32_t* div_n, uint32_t* clkcnt, uint32_t baseClock, uint32_t targetFreq)
  {
    uint32_t diff = INT32_MAX;
    *div_n = 256;
    *div_a = 63;
    *div_b = 62;
    *clkcnt = 64;
    uint32_t start_cnt = std::min<uint32_t>(64u, (baseClock / (targetFreq * 2) + 1));
    uint32_t end_cnt = std::max<uint32_t>(2u, baseClock / 256u / targetFreq);
    if (start_cnt <= 2) { end_cnt = 1; }
    for (uint32_t cnt = start_cnt; diff && cnt >= end_cnt; --cnt)
    {
      float fdiv = (float)baseClock / cnt / targetFreq;
      uint32_t n = std::max<uint32_t>(2u, (uint32_t)fdiv);
      fdiv -= n;

      for (uint32_t a = 63; diff && a > 0; --a)
      {
        uint32_t b = roundf(fdiv * a);
        if (a == b && n == 256) {
          break;
        }
        uint32_t freq = baseClock / ((n * cnt) + (float)(b * cnt) / (float)a);
        uint32_t d = abs((int)targetFreq - (int)freq);
        if (diff <= d) { continue; }
        diff = d;
        *clkcnt = cnt;
        *div_n = n;
        *div_b = b;
        *div_a = a;
        if (b == 0 || a == b) {
          break;
        }
      }
    }
    if (*div_a == *div_b)
    {
        *div_b = 0;
        *div_n += 1;
    }
  }

  uint32_t get_pkg_ver(void)
  {
#if defined ( USE_ESP_EFUSE_GET_PKG_VER )
    return esp_efuse_get_pkg_ver();
#else
    uint32_t pkg_ver = REG_GET_FIELD(EFUSE_BLK0_RDATA3_REG, EFUSE_RD_CHIP_VER_PKG);
    if (pkg_ver == EFUSE_RD_CHIP_VER_PKG_ESP32PICOD4)
    {
#if defined ( SYSCON_DATE_REG )
      if (REG_READ(SYSCON_DATE_REG) & 0x80000000)
#else
      if (REG_READ(APB_CTRL_DATE_REG) & 0x80000000)
#endif
      { // ESP32PICOV302
        return 6;
      }
    }
    return pkg_ver;
#endif
  }

  int32_t search_dma_out_ch(int peripheral_select)
  {
#if defined ( SOC_GDMA_SUPPORTED ) && defined ( DMA_OUT_PERI_SEL_CH0_REG )
    // ESP32C3: SPI2==0
    // ESP32S3: SPI2==0 / SPI3==1
    // SOC_GDMA_TRIG_PERIPH_SPI3
    // SOC_GDMA_TRIG_PERIPH_LCD0
    // GDMAペリフェラルレジスタの配列を順に調べてペリフェラル番号が一致するDMAチャンネルを特定する;
    for (int i = 0; i < SOC_GDMA_PAIRS_PER_GROUP_MAX; ++i)
    {
#if defined AXI_DMA_OUT_PERI_SEL_CH0_REG
      bool hit = (*reg(DMA_OUT_PERI_SEL_CH0_REG + i * sizeof(AXI_DMA.out[0])) & AXI_DMA_PERI_OUT_SEL_CH0_M) == peripheral_select;
#else
   // ESP_LOGD("DBG","GDMA.channel:%d peri_sel:%d", i, GDMA.channel[i].out.peri_sel.sel);
      bool hit = (*reg(DMA_OUT_PERI_SEL_CH0_REG + i * SIZE_OF_DMA_CH) & DMA_PERI_OUT_SEL_CH0_M) == peripheral_select;
#endif
      if (hit)
      {
// ESP_LOGD("DBG","GDMA.channel:%d hit", i);
        return i;
      }
    }
#endif
    return -1;
  }

  int32_t search_dma_in_ch(int peripheral_select)
  {
#if defined ( SOC_GDMA_SUPPORTED ) && defined ( DMA_IN_PERI_SEL_CH0_REG )
    // ESP32C3: SPI2==0
    // ESP32S3: SPI2==0 / SPI3==1
    // SOC_GDMA_TRIG_PERIPH_SPI3
    // SOC_GDMA_TRIG_PERIPH_LCD0
    // GDMAペリフェラルレジスタの配列を順に調べてペリフェラル番号が一致するDMAチャンネルを特定する;
    for (int i = 0; i < SOC_GDMA_PAIRS_PER_GROUP_MAX; ++i)
    {
#if defined AXI_DMA_OUT_PERI_SEL_CH0_REG
      bool hit = (*reg(DMA_IN_PERI_SEL_CH0_REG + i * sizeof(AXI_DMA.in[0])) & AXI_DMA_PERI_IN_SEL_CH0_M) == peripheral_select;
#else
   // ESP_LOGD("DBG","GDMA.channel:%d peri_sel:%d", i, GDMA.channel[i].out.peri_sel.sel);
      bool hit = (*reg(DMA_IN_PERI_SEL_CH0_REG + i * SIZE_OF_DMA_CH) & DMA_PERI_IN_SEL_CH0_M) == peripheral_select;
#endif
      if (hit)
      {
// ESP_LOGD("DBG","GDMA.channel:%d hit", i);
        return i;
      }
    }
#endif
    return -1;
  }

  void debug_memory_dump(const void* src, size_t len)
  {
    auto s = (const uint32_t*)src;
    do
    {
      printf("0x%08x = 0x%08x\n", (int)s, (int)s[0]);
      ++s;
      len -= 4;
    } while (len > 0);
  }

//----------------------------------------------------------------------------

  void pinMode(int_fast16_t pin, pin_mode_t mode)
  {
    auto gpio_num = (gpio_num_t)pin;
    if ((size_t)gpio_num >= GPIO_NUM_MAX) return;

    /// GPIO OUTPUT enの場合はGPIO_ENABLE_W1TS, disの場合はGPIO_ENABLE_W1TCの該当ビットを立てる。
    /// レジスタのアドレスをテーブル化しておき、演算で対象レジスタを切り替える。
    static constexpr volatile uint32_t* gpio_en_regs[] =
    {
      (volatile uint32_t*)GPIO_ENABLE_W1TC_REG,
      (volatile uint32_t*)GPIO_ENABLE_W1TS_REG,
#if defined ( GPIO_ENABLE1_W1TC_REG )
      (volatile uint32_t*)GPIO_ENABLE1_W1TC_REG,
      (volatile uint32_t*)GPIO_ENABLE1_W1TS_REG,
#endif
    };
    /// pin番号が32未満かどうかで分岐する。 bit0は OUTPUT en。
    // auto gpio_en_reg = gpio_en_regs[((pin >> 5) << 1) + (mode == pin_mode_t::output ? 1 : 0)];

    auto io_mux_reg = (volatile uint32_t*)(_lgfx_io_mux_reg(pin));
    auto io_mux_val = *io_mux_reg; // &  ~(FUN_PU_M | FUN_PD_M | SLP_PU_M | SLP_PD_M | MCU_SEL_M);

#if SOC_RTCIO_INPUT_OUTPUT_SUPPORTED
    if (!LGFX_GPIO_RTC_INDEPENDENT && rtc_gpio_is_valid_gpio(gpio_num)) {
      rtc_gpio_deinit(gpio_num);
      if (mode == pin_mode_t::input_pulldown)
      { rtc_gpio_pulldown_en((gpio_num_t)pin); }
      else
      { rtc_gpio_pulldown_dis((gpio_num_t)pin); }

      if (mode == pin_mode_t::input_pullup)
      { rtc_gpio_pullup_en((gpio_num_t)pin); }
      else
      { rtc_gpio_pullup_dis((gpio_num_t)pin); }
    }
    else
#endif
    {
      io_mux_val &= ~(FUN_PU_M | FUN_PD_M | SLP_PU_M | SLP_PD_M);
      switch (mode) {
      case pin_mode_t::input_pullup:    io_mux_val |= FUN_PU_M | SLP_PU_M;   break;
      case pin_mode_t::input_pulldown:  io_mux_val |= FUN_PD_M | SLP_PD_M;   break;
      default:   break;
      }
    }
    io_mux_val &= ~(MCU_SEL_M);
    io_mux_val |= FUN_IE_M | (PIN_FUNC_GPIO << MCU_SEL_S);

    *io_mux_reg = io_mux_val;

    // Register struct member names differ per chip; delegate to the LL/ROM API that absorbs the
    // naming differences
#if __has_include(<hal/gpio_ll.h>)
    if (mode == pin_mode_t::output) { gpio_ll_od_disable(&GPIO, (gpio_num_t)pin); }
    else                            { gpio_ll_od_enable (&GPIO, (gpio_num_t)pin); } // OpenDrain
#else // ESP-IDF v3 系 (無印 ESP32 のみ)
    GPIO.pin[pin].pad_driver = (mode == pin_mode_t::output) ? 0 : 1; // 1 = OpenDrain / 0 = normal output
#endif
    if (mode != pin_mode_t::output) {
      gpio_hi(pin);
    }
    auto gpio_en_reg = gpio_en_regs[((pin >> 5) << 1) + 1];
    *gpio_en_reg = 1u << (pin & 31);
#if __has_include(<esp_rom_gpio.h>)
    esp_rom_gpio_connect_out_signal(pin, SIG_GPIO_OUT_IDX, false, false);
#else // ESP-IDF v3 系 (無印 ESP32 のみ)
    GPIO.func_out_sel_cfg[pin].func_sel = SIG_GPIO_OUT_IDX;
#endif
  }

//----------------------------------------------------------------------------

  namespace gpio
  {
    // LP-I2C routing is retained by the low-power domain across a CPU reset.
    // Releasing it makes takeover by a normal GPIO/peripheral idempotent even
    // when the previous user did not shut the low-power controller down.
    void release_lp_pad(int pin_num)
    {
#if !defined (LGFX_LP_I2C_NUM)
 #error "LGFX_LP_I2C_NUM must be defined before release_lp_pad"
#endif
      // C61 exposes independently owned RTC/LP pads but describes its sole I2C
      // controller as HP, so SOC_LP_I2C_NUM is intentionally absent there.
#if (LGFX_LP_I2C_NUM > 0 || defined (CONFIG_IDF_TARGET_ESP32C61)) \
 && defined (SOC_RTCIO_PIN_COUNT) && SOC_RTCIO_PIN_COUNT > 0
      const auto gpio_num = static_cast<gpio_num_t>(pin_num);
      if (pin_num >= 0 && rtc_gpio_is_valid_gpio(gpio_num))
      {
        rtc_gpio_deinit(gpio_num);
      }
#else
      (void)pin_num;
#endif
    }

#if !LGFX_GPIO_RTC_INDEPENDENT
    static bool rtc_pad_register(size_t pin_num, volatile uint32_t*& reg, uint32_t& mask)
    {
      if (pin_num >= GPIO_NUM_MAX) { return false; }
#if __has_include(<hal/rtc_io_periph.h>) || __has_include(<soc/rtc_io_periph.h>)
      const int rtc_num = rtc_io_num_map[pin_num];
      if (rtc_num < 0) { return false; }
      const auto& desc = rtc_io_desc[rtc_num];
#else
      const auto& desc = rtc_gpio_desc[pin_num];
#endif
      if (!desc.reg) { return false; }
      reg = reinterpret_cast<volatile uint32_t*>(desc.reg);
      mask = desc.mux | desc.ie | desc.pullup | desc.pulldown;
      return true;
    }
#endif

    pin_backup_t::pin_backup_t(int pin_num)
    : _pin_num { static_cast<gpio_num_t>(pin_num) }
    {
      backup();
    }

    void pin_backup_t::backup(void)
    {
      auto pin_num = (size_t)_pin_num;
#if !LGFX_GPIO_RTC_INDEPENDENT
      volatile uint32_t* rtc_reg;
      uint32_t rtc_mask;
      _rtc_reg = rtc_pad_register(pin_num, rtc_reg, rtc_mask) ? *rtc_reg & rtc_mask : 0;
#endif
      if (pin_num < GPIO_NUM_MAX)
      {
        _io_mux_gpio_reg   = *reinterpret_cast<uint32_t*>(_lgfx_io_mux_reg(pin_num));
        _gpio_pin_reg      = *reinterpret_cast<uint32_t*>(GPIO_PIN0_REG              + (pin_num * 4));
        _gpio_func_out_reg = *reinterpret_cast<uint32_t*>(GPIO_FUNC0_OUT_SEL_CFG_REG + (pin_num * 4));
#if defined ( GPIO_ENABLE1_REG )
        _gpio_enable = *reinterpret_cast<uint32_t*>(((pin_num & 32) ? GPIO_ENABLE1_REG : GPIO_ENABLE_REG)) & (1 << (pin_num & 31));
        _gpio_out    = *reinterpret_cast<uint32_t*>(((pin_num & 32) ? GPIO_OUT1_REG    : GPIO_OUT_REG   )) & (1 << (pin_num & 31));
#else
        _gpio_enable = *reinterpret_cast<uint32_t*>(GPIO_ENABLE_REG) & (1 << (pin_num & 31));
        _gpio_out    = *reinterpret_cast<uint32_t*>(GPIO_OUT_REG   ) & (1 << (pin_num & 31));
#endif
        _in_func_num = -1;

        size_t func_num = ((_gpio_func_out_reg >> GPIO_FUNC0_OUT_SEL_S) & GPIO_FUNC0_OUT_SEL_V);
        // The input selector of a signal holds the GPIO number routed to it,
        // not a signal number, so the pin is matched against the pin number.
        // A selector only counts while the signal goes through the GPIO matrix;
        // otherwise it is a stale value and the signal belongs to no pin here.
        if (func_num < sizeof(GPIO.func_in_sel_cfg) / sizeof(GPIO.func_in_sel_cfg[0])) {
#if defined ( GPIO_FUNC0_IN_SEL_CFG_REG )
          _gpio_func_in_reg = *reinterpret_cast<uint32_t*>(GPIO_FUNC0_IN_SEL_CFG_REG + (func_num * 4));
          bool hit = (_gpio_func_in_reg & GPIO_SIG0_IN_SEL)
                  && pin_num == ((_gpio_func_in_reg >> GPIO_FUNC0_IN_SEL_S) & GPIO_FUNC0_IN_SEL_V);
#else
          _gpio_func_in_reg = *reinterpret_cast<uint32_t*>(GPIO_FUNC1_IN_SEL_CFG_REG + ((func_num - 1) * 4));
          bool hit = (_gpio_func_in_reg & GPIO_SIG1_IN_SEL)
                  && pin_num == ((_gpio_func_in_reg >> GPIO_FUNC1_IN_SEL_S) & GPIO_FUNC1_IN_SEL_V);
#endif
          if (hit) {
            _in_func_num = func_num;
// ESP_LOGD("DEBUG","backup pin:%d : func_num:%d", pin_num, _in_func_num);
          }
        }
      }
    }

    bool pin_backup_t::matches_current(void) const
    {
      if ((size_t)_pin_num >= GPIO_NUM_MAX) { return false; }

      const pin_backup_t current(_pin_num);
      return _io_mux_gpio_reg   == current._io_mux_gpio_reg
          && _gpio_pin_reg      == current._gpio_pin_reg
          && _gpio_func_out_reg == current._gpio_func_out_reg
          && _gpio_enable       == current._gpio_enable
          && _gpio_out          == current._gpio_out
          && _in_func_num       == current._in_func_num
#if !LGFX_GPIO_RTC_INDEPENDENT
          && _rtc_reg           == current._rtc_reg
#endif
          && ((uint16_t)_in_func_num >= 256
           || _gpio_func_in_reg == current._gpio_func_in_reg);
    }

    void pin_backup_t::restore(void)
    {
      auto pin_num = (size_t)_pin_num;
      if (pin_num < GPIO_NUM_MAX)
      {
        uint32_t pin_mask = 1 << (pin_num & 31);
#if defined ( GPIO_ENABLE1_REG )
        auto gpio_enable_w1ts = reinterpret_cast<volatile uint32_t*>((pin_num & 32) ? GPIO_ENABLE1_W1TS_REG : GPIO_ENABLE_W1TS_REG);
        auto gpio_enable_w1tc = reinterpret_cast<volatile uint32_t*>((pin_num & 32) ? GPIO_ENABLE1_W1TC_REG : GPIO_ENABLE_W1TC_REG);
#else
        auto gpio_enable_w1ts = reinterpret_cast<volatile uint32_t*>(GPIO_ENABLE_W1TS_REG);
        auto gpio_enable_w1tc = reinterpret_cast<volatile uint32_t*>(GPIO_ENABLE_W1TC_REG);
#endif
        // Stop driving before anything else changes what driving would mean.
        // Restoring the pad configuration can turn an open drain output back
        // into a push-pull one, and the latch left behind by whoever borrowed
        // the pin is usually high - the pin would drive that high for as long
        // as it takes to reach the latch below.
        *gpio_enable_w1tc = pin_mask;
        *(_gpio_out ? get_gpio_hi_reg(_pin_num) : get_gpio_lo_reg(_pin_num)) = pin_mask;

#if !LGFX_GPIO_RTC_INDEPENDENT
        volatile uint32_t* rtc_reg;
        uint32_t rtc_mask;
        if (rtc_pad_register(pin_num, rtc_reg, rtc_mask)) {
          // Return RTC ownership after stopping digital output and restoring its
          // latch; an RTC-owned pad stays disconnected during digital restore.
#ifdef portENTER_CRITICAL_SAFE
          portENTER_CRITICAL_SAFE(&rtc_spinlock);
#else
          portENTER_CRITICAL(&rtc_spinlock);
#endif
          *rtc_reg = (*rtc_reg & ~rtc_mask) | _rtc_reg;
#ifdef portEXIT_CRITICAL_SAFE
          portEXIT_CRITICAL_SAFE(&rtc_spinlock);
#else
          portEXIT_CRITICAL(&rtc_spinlock);
#endif
        }
#endif

  // ESP_LOGD("DEBUG","restore pin:%d ", pin_num);
  // ESP_LOGD("DEBUG","restore IO_MUX_GPIO0_REG          :%08x -> %08x ", *reinterpret_cast<uint32_t*>(GPIO_PIN_MUX_REG[pin_num]                 ), _io_mux_gpio_reg   );
  // ESP_LOGD("DEBUG","restore GPIO_PIN0_REG             :%08x -> %08x ", *reinterpret_cast<uint32_t*>(GPIO_PIN0_REG              + (pin_num * 4)), _gpio_pin_reg      );
  // ESP_LOGD("DEBUG","restore GPIO_FUNC0_OUT_SEL_CFG_REG:%08x -> %08x ", *reinterpret_cast<uint32_t*>(GPIO_FUNC0_OUT_SEL_CFG_REG + (pin_num * 4)), _gpio_func_out_reg );
        *reinterpret_cast<uint32_t*>(_lgfx_io_mux_reg(_pin_num)) = _io_mux_gpio_reg;
        *reinterpret_cast<uint32_t*>(GPIO_PIN0_REG              + (pin_num * 4)) = _gpio_pin_reg;
        *reinterpret_cast<uint32_t*>(GPIO_FUNC0_OUT_SEL_CFG_REG + (pin_num * 4)) = _gpio_func_out_reg;

        // Route the input back only after the pad configuration, so it is not
        // reconnected to a pad still set up by the borrower (e.g. with its input
        // buffer disabled).
        if ((uint16_t)_in_func_num < 256) {
          GPIO.func_in_sel_cfg[_in_func_num].val = _gpio_func_in_reg;
        }

        // The pin drives again only once it is configured and holding the level
        // it held before. Set and clear go through their own registers so a pin
        // being restored on another core is not caught in a read-modify-write.
        if (_gpio_enable) { *gpio_enable_w1ts = pin_mask; }
        else              { *gpio_enable_w1tc = pin_mask; }
      }
    }

    bool command(command_t cmd, uint8_t val)
    {
      bool res = false;
      switch (cmd)
      {
      case command_read:       res = gpio_in(val); break;
      case command_write_low:  gpio_lo(val); break;
      case command_write_high: gpio_hi(val); break;
      case command_delay:      delay(val); break;
      case command_delay_usec: delayMicroseconds(val); break;
      default:
        if ((cmd >> 2) == (command_mode_output >> 2)) {
          pin_mode_t mode = pin_mode_t::output;
          switch (cmd)
          {
          case command_mode_input:          mode = pin_mode_t::input;          break;
          case command_mode_input_pulldown: mode = pin_mode_t::input_pulldown; break;
          case command_mode_input_pullup:   mode = pin_mode_t::input_pullup;   break;
          default: break;
          }
          pinMode(val, mode);
        }
        break;
      }
      return res;
    }

    uint32_t command(const uint8_t* cmd_list)
    {
      uint32_t result = 0;
      while (cmd_list[0] != command_end)
      {
        auto cmd = (command_t)cmd_list[0];
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
        bool res = command(cmd, cmd_list[1]);
        if (cmd == command_read) {
          result = (result << 1) + res;
        }
        cmd_list += 2;
      }
      return result;
    }
  }

//----------------------------------------------------------------------------

  namespace spi
  {

#if !defined ( SPI_MOSI_DLEN_REG )
    static constexpr uint32_t SPI_EXECUTE = SPI_USR | SPI_UPDATE;
    #define SPI_MOSI_DLEN_REG(i) (REG_SPI_BASE(i) + 0x1C)
    #define SPI_MISO_DLEN_REG(i) (REG_SPI_BASE(i) + 0x1C)
#else
    static constexpr uint32_t SPI_EXECUTE = SPI_USR;
#endif

#if !defined (CONFIG_IDF_TARGET) || defined (CONFIG_IDF_TARGET_ESP32)
 // ESP-IDF 6 keeps VSPI_HOST only in a chip-specific hal/spi_types.h that
 // can be shadowed by the generic include path; SPI3_HOST is an enum value
 // (not a macro), so check the IDF version instead of defined(SPI3_HOST).
 #if defined (VSPI_HOST)
   static constexpr int default_spi_host = VSPI_HOST;
 #elif defined (ESP_IDF_VERSION_MAJOR) && (ESP_IDF_VERSION_MAJOR >= 5)
   static constexpr int default_spi_host = SPI3_HOST;
 #else
   static constexpr int default_spi_host = SPI2_HOST;
 #endif
    static constexpr int spi_periph_num = 3;
#else
    static constexpr int default_spi_host = SPI2_HOST;
    static constexpr int spi_periph_num = SOC_SPI_PERIPH_NUM;
#endif

#if defined ( ARDUINO )
    static spi_t* _spi_handle[spi_periph_num] = {nullptr};
#endif
    static spi_device_handle_t _spi_dev_handle[spi_periph_num] = {nullptr};

// ------------------------------------------------------------------------
// Software SPI ( soft_spi.inl ), reached through the negative host numbers.

#define LGFX_INTERNAL_SOFT_SPI
#include "../soft_spi.inl"

// ------------------------------------------------------------------------

    // Clear stale open-drain state on the bus pins.
    // spi_bus_initialize does not clear the pad open-drain flag (ESP-IDF v6
    // no longer configures it at all), so a pin left in open-drain mode by a
    // previous use may not rise fast enough at typical SPI clock rates.
    static void clear_open_drain(std::initializer_list<int> pins)
    {
      for (int pin : pins)
      {
        if ((size_t)pin < GPIO_NUM_MAX)
        {
#if __has_include(<hal/gpio_ll.h>)
          gpio_ll_od_disable(&GPIO, (gpio_num_t)pin);
#else // ESP-IDF v3 (plain ESP32 only)
          GPIO.pin[pin].pad_driver = 0;
#endif
        }
      }
    }

    cpp::result<void, error_t> init(int spi_host, int spi_sclk, int spi_miso, int spi_mosi)
    {
      return init(spi_host, spi_sclk, spi_miso, spi_mosi, 0); // SPI_DMA_CH_AUTO;
    }

    cpp::result<void, error_t> init(int spi_host, int spi_sclk, int spi_miso, int spi_mosi, int dma_channel)
    {
//ESP_LOGI("LGFX","spi::init host:%d, sclk:%d, miso:%d, mosi:%d, dma:%d", spi_host, spi_sclk, spi_miso, spi_mosi, dma_channel);
      if (spi_host < 0)
      {
        return soft_spi_init(spi_host, spi_sclk, spi_miso, spi_mosi);
      }

      uint32_t spi_port = (spi_host + 1);
      (void)spi_port;

      if (spi_sclk >= 0) {
        gpio_lo(spi_sclk); // ここでLOWにしておくことで、pinMode変更によるHIGHパルスが出力されるのを防止する (CSなしパネル対策);
      }
#if defined (ARDUINO) && __has_include (<SPI.h>) // Arduino ESP32
      if (spi_host == default_spi_host)
      {
        SPI.end();
        SPI.begin(spi_sclk, spi_miso, spi_mosi);
        _spi_handle[spi_host] = SPI.bus();
      }
      if (_spi_handle[spi_host] == nullptr)
      {
        auto spi_num = spi_port;
#if defined ( CONFIG_IDF_TARGET_ESP32S3 ) || defined ( CONFIG_IDF_TARGET_ESP32P4 )
        spi_num = HSPI;
        if (spi_host == SPI2_HOST) { spi_num = FSPI; }
#endif
        _spi_handle[spi_host] = spiStartBus(spi_num, SPI_CLK_EQU_SYSCLK, 0, 0);
      }

#endif

 // バスの設定にはESP-IDFのSPIドライバを使用する。;
      if (_spi_dev_handle[spi_host] == nullptr)
      {
        // Zero-initialize, following ESP-IDF's own aggregate-initializer convention: every current
        // non-pin field is valid at 0 (notably dma_burst_size = 0 selects the driver default on v6.1,
        // and data_io_default_level = 0 is the Low level used before). Unused pin fields are set
        // to -1 explicitly because 0 would mean GPIO0.
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = spi_mosi;
        buscfg.miso_io_num = spi_miso;
        buscfg.sclk_io_num = spi_sclk;
        buscfg.quadwp_io_num = -1;
        buscfg.quadhd_io_num = -1;
        buscfg.max_transfer_sz = 1;
        buscfg.flags = SPICOMMON_BUSFLAG_MASTER;
        buscfg.intr_flags = 0;
#if defined (ESP_IDF_VERSION_VAL)
  #if (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(4, 4, 0))
        buscfg.data4_io_num = -1;
        buscfg.data5_io_num = -1;
        buscfg.data6_io_num = -1;
        buscfg.data7_io_num = -1;
  #endif
  #if (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 2, 0))
        buscfg.isr_cpu_id = ESP_INTR_CPU_AFFINITY_AUTO;
  #elif (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 1, 0))
        buscfg.isr_cpu_id = INTR_CPU_ID_AUTO;
  #endif
#endif
#if defined (ARDUINO) && defined ( PCR_SPI2_CLKM_CONF_REG )
        // Arduino SPI computes its dividers for the clock source it selected, but the ESP-IDF master
        // driver selects another source when the first device is added (PLL on the ESP32-C6 / C61 in
        // ESP-IDF 5.x), so the actual SCLK would differ from what Arduino computed.
        // Put back the source Arduino selected; transactions here read the current source anyway.
        constexpr uint32_t clkm_mask = PCR_SPI2_CLKM_SEL_M
 #if defined ( PCR_SPI2_CLKM_DIV_NUM_M )
                                     | PCR_SPI2_CLKM_DIV_NUM_M
 #endif
                                     ;
        const uint32_t saved_clkm = REG_READ(PCR_SPI2_CLKM_CONF_REG) & clkm_mask;
#endif
        if (ESP_OK != spi_bus_initialize(static_cast<spi_host_device_t>(spi_host), &buscfg, dma_channel))
        {
          ESP_LOGW("LGFX", "Failed to spi_bus_initialize. ");
        }

        spi_device_interface_config_t devcfg;
        memset(&devcfg, 0, sizeof(devcfg));
        devcfg.clock_speed_hz = 10000000;
        devcfg.spics_io_num = -1;
        devcfg.flags = SPI_DEVICE_3WIRE | SPI_DEVICE_HALFDUPLEX;
        devcfg.queue_size = 1;
        if (ESP_OK != spi_bus_add_device(static_cast<spi_host_device_t>(spi_host), &devcfg, &_spi_dev_handle[spi_host])) {
          ESP_LOGW("LGFX", "Failed to spi_bus_add_device. ");
        }
#if defined (ARDUINO) && defined ( PCR_SPI2_CLKM_CONF_REG )
        if (spi_host == SPI2_HOST && _spi_handle[spi_host] != nullptr)
        {
          REG_WRITE(PCR_SPI2_CLKM_CONF_REG, (REG_READ(PCR_SPI2_CLKM_CONF_REG) & ~clkm_mask) | saved_clkm);
        }
#endif
      }

      clear_open_drain({ spi_sclk, spi_mosi, spi_miso });

      writereg(SPI_USER_REG(spi_port), SPI_USR_MOSI | SPI_USR_MISO | SPI_DOUTDIN);  // need SD card access (full duplex setting)
      writereg(SPI_CTRL_REG(spi_port), 0);
#if defined ( SPI_CTRL1_REG )
      writereg(SPI_CTRL1_REG(spi_port), 0);
#endif
#if defined ( SPI_CTRL2_REG )
      writereg(SPI_CTRL2_REG(spi_port), 0);
#endif

      return {};
    }




#if defined LGFX_USE_QSPI

    cpp::result<void, error_t> initQuad(int spi_host, int spi_sclk, int spi_io0, int spi_io1, int spi_io2, int spi_io3)
    {
      return initQuad(spi_host, spi_sclk, spi_io0, spi_io1, spi_io2, spi_io3, 0); // SPI_DMA_CH_AUTO;
    }

    cpp::result<void, error_t> initQuad(int spi_host, int spi_sclk, int spi_io0, int spi_io1, int spi_io2, int spi_io3, int dma_channel)
    {
      //ESP_LOGI("LGFX","spi::init host:%d, sclk:%d, miso:%d, mosi:%d, dma:%d", spi_host, spi_sclk, spi_miso, spi_mosi, dma_channel);
      if (spi_host < 0) { return cpp::fail(error_t::invalid_arg); }  // the software hosts are single bit only
      uint32_t spi_port = (spi_host + 1);
      (void)spi_port;

      if (spi_sclk >= 0) {
        gpio_lo(spi_sclk); // ここでLOWにしておくことで、pinMode変更によるHIGHパルスが出力されるのを防止する (CSなしパネル対策);
      }

      // バスの設定にはESP-IDFのSPIドライバを使用する。;
      if (_spi_dev_handle[spi_host] == nullptr)
      {

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"

        spi_bus_config_t buscfg = {
            .data0_io_num    = spi_io0,
            .data1_io_num    = spi_io1,
            .sclk_io_num     = spi_sclk,
            .data2_io_num    = spi_io2,
            .data3_io_num    = spi_io3,
            .max_transfer_sz = 1,
            .flags           = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_GPIO_PINS,
            .intr_flags      = 0
        };

        if (ESP_OK != spi_bus_initialize(static_cast<spi_host_device_t>(spi_host), &buscfg, dma_channel))
        {
          ESP_LOGW("LGFX", "Failed to spi_bus_initialize. ");
        }

        spi_device_interface_config_t devcfg = {
          .command_bits = 0,
          .address_bits = 0,
          .dummy_bits = 0,
          .mode = 0,
          .duty_cycle_pos = 0,
          .cs_ena_pretrans = 0,
          .cs_ena_posttrans = 0,
          .clock_speed_hz = (int)getApbFrequency()>>1,
          .input_delay_ns = 0,
          .spics_io_num = -1,
          .flags = SPI_DEVICE_3WIRE | SPI_DEVICE_HALFDUPLEX,
          .queue_size = 1,
          .pre_cb = nullptr,
          .post_cb = nullptr
        };

        if (ESP_OK != spi_bus_add_device(static_cast<spi_host_device_t>(spi_host), &devcfg, &_spi_dev_handle[spi_host]))
        {
          ESP_LOGW("LGFX", "Failed to spi_bus_add_device. ");
        }
      }

#pragma GCC diagnostic pop

      clear_open_drain({ spi_sclk, spi_io0, spi_io1, spi_io2, spi_io3 });

      writereg(SPI_USER_REG(spi_port), SPI_USR_MOSI | SPI_USR_MISO | SPI_DOUTDIN);  // need SD card access (full duplex setting)
      writereg(SPI_CTRL_REG(spi_port), 0);
      #if defined ( SPI_CTRL1_REG )
      writereg(SPI_CTRL1_REG(spi_port), 0);
      #endif
      #if defined ( SPI_CTRL2_REG )
      writereg(SPI_CTRL2_REG(spi_port), 0);
      #endif

      return {};
    }


#endif



    void release(int spi_host)
    {
//ESP_LOGI("LGFX","spi::release");
      if (spi_host < 0)
      {
        soft_spi_release(spi_host);
        return;
      }
#if defined (ARDUINO) && __has_include (<SPI.h>) // Arduino ESP32
      if (_spi_handle[spi_host] != nullptr)
      {
        if (spi_host == default_spi_host)
        {
          SPI.end();
        }
        else
        {
          spiStopBus(_spi_handle[spi_host]);
        }
        _spi_handle[spi_host] = nullptr;
      }
#endif
      if (_spi_dev_handle[spi_host] != nullptr)
      {
        spi_bus_remove_device(_spi_dev_handle[spi_host]);
        spi_bus_free(static_cast<spi_host_device_t>(spi_host));
        _spi_dev_handle[spi_host] = nullptr;
      }
    }

    void beginTransaction(int spi_host)
    {
      if (spi_host < 0)
      {
        soft_spi_beginTransaction(spi_host);
        return;
      }
#if defined (ARDUINO) // Arduino ESP32
      spiSimpleTransaction(_spi_handle[spi_host]);
#else // ESP-IDF
      if (_spi_dev_handle[spi_host]) {
        if (ESP_OK != spi_device_acquire_bus(_spi_dev_handle[spi_host], portMAX_DELAY)) {
          ESP_LOGW("LGFX", "Failed to spi_device_acquire_bus. ");
        }
#if defined ( SOC_GDMA_SUPPORTED )
        writereg(SPI_DMA_CONF_REG((spi_host + 1)), 0); /// Clear previous transfer
#endif
      }
#endif
    }

    void beginTransaction(int spi_host, uint32_t freq, int spi_mode)
    {
      if (spi_host < 0)
      {
        soft_spi_beginTransaction(spi_host, freq, spi_mode);
        return;
      }
      uint32_t spi_port = (spi_host + 1);
      (void)spi_port;
      // Bus acquisition may select a different source or pre-divider.
      beginTransaction(spi_host);
      uint32_t clkdiv = FreqToClockDiv(getSpiClockFrequency(spi_host), freq);

      uint32_t user = SPI_USR_MOSI | SPI_USR_MISO | SPI_DOUTDIN;
      if (spi_mode == 1 || spi_mode == 2) user |= SPI_CK_OUT_EDGE;
      uint32_t pin = (spi_mode & 2) ? SPI_CK_IDLE_EDGE : 0;
      pin = pin
#if defined ( SPI_CS0_DIS )
            | SPI_CS0_DIS
#endif
#if defined ( SPI_CS1_DIS )
            | SPI_CS1_DIS
#endif
#if defined ( SPI_CS2_DIS )
            | SPI_CS2_DIS
#endif
#if defined ( SPI_CS3_DIS )
            | SPI_CS3_DIS
#endif
#if defined ( SPI_CS4_DIS )
            | SPI_CS4_DIS
#endif
#if defined ( SPI_CS5_DIS )
            | SPI_CS5_DIS
#endif
      ;

      writereg(SPI_USER_REG(spi_port), user);
#if defined (SPI_PIN_REG)
      writereg(SPI_PIN_REG(spi_port), pin);
#else
      writereg(SPI_MISC_REG( spi_port), pin);
#endif
      writereg(SPI_CLOCK_REG(spi_port), clkdiv);

#if defined ( SPI_UPDATE )
      writereg(SPI_CMD_REG(spi_port), SPI_UPDATE);
#endif
    }

    void endTransaction(int spi_host)
    {
      if (spi_host < 0) { return; }  // a software host holds nothing to release
      if (_spi_dev_handle[spi_host]) {
#if defined (ARDUINO) // Arduino ESP32
        spiEndTransaction(_spi_handle[spi_host]);
#else // ESP-IDF
        spi_device_release_bus(_spi_dev_handle[spi_host]);
#endif
      }
    }

    void endTransaction(int spi_host, int spi_cs)
    {
      endTransaction(spi_host);
      gpio_hi(spi_cs);
    }

    void writeBytes(int spi_host, const uint8_t* data, size_t len)
    {
      if (spi_host < 0)
      {
        soft_spi_writeBytes(spi_host, data, len);
        return;
      }
      uint32_t spi_port = (spi_host + 1);
      (void)spi_port;
      if (len > 64) len = 64;
      wreg_write_bytes(reinterpret_cast<volatile uint32_t*>(SPI_W0_REG(spi_port)), data, len);
      writereg(SPI_MOSI_DLEN_REG(spi_port), (len << 3) - 1);
      writereg(SPI_CMD_REG(      spi_port), SPI_EXECUTE);
      while (*reg(SPI_CMD_REG(spi_port)) & SPI_USR);
    }

    void readBytes(int spi_host, uint8_t* data, size_t len)
    {
      if (spi_host < 0)
      {
        soft_spi_readBytes(spi_host, data, len);
        return;
      }
      uint32_t spi_port = (spi_host + 1);
      (void)spi_port;
      if (len > 64) len = 64;
      wreg_write_bytes(reinterpret_cast<volatile uint32_t*>(SPI_W0_REG(spi_port)), data, len);
      writereg(SPI_MOSI_DLEN_REG(spi_port), (len << 3) - 1);
      writereg(SPI_CMD_REG(      spi_port), SPI_EXECUTE);
      while (*reg(SPI_CMD_REG(spi_port)) & SPI_USR);

      wreg_read_bytes(data, reinterpret_cast<const volatile uint32_t*>(SPI_W0_REG(spi_port)), len);
    }
  }

//----------------------------------------------------------------------------
  namespace i2c
  {
#if __has_include( <core_version.h> )
  #include <core_version.h>
#endif

// TwoWire::end() exists from core 2.0.1 (0x44c11981 is 2.0.0). Some board packages lack
// core_version.h; they are judged by esp_arduino_version.h, which 2.0.1 and 2.0.2 still
// report as 2.0.0, hence the git version first.
#if defined ( ARDUINO ) && __has_include (<Wire.h>) && defined ( ESP_IDF_VERSION_VAL )
 #if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(4, 0, 0)
  #if defined ( ARDUINO_ESP32_GIT_VER )
   #if ARDUINO_ESP32_GIT_VER != 0x44c11981
    #define LGFX_TWOWIRE_HAS_END
   #endif
  #elif defined ( ESP_ARDUINO_VERSION_VAL )
   #if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(2, 0, 1)
    #define LGFX_TWOWIRE_HAS_END
   #endif
  #endif
 #endif
#endif

// Register layout of the I2C block. Only the older chips are named; anything not
// listed is taken to carry the current layout, so a new target lands there rather
// than on the ESP32 one.
//   0: ESP32 (and targetless builds)  fifo_data / status_reg / timeout.tout / int_raw.ack_err
//   1: ESP32-S2                        as 0, but int_raw.nack
//   2: ESP32-C3                        fifo_data / sr / timeout.time_out_value / *_period.period
//   3: everything newer                data / sr / to / scl_high_period.scl_high_period / *_int_raw
#if !defined ( CONFIG_IDF_TARGET ) || defined ( CONFIG_IDF_TARGET_ESP32 )
 #define LGFX_I2C_REG_LAYOUT 0
#elif defined ( CONFIG_IDF_TARGET_ESP32S2 )
 #define LGFX_I2C_REG_LAYOUT 1
#elif defined ( CONFIG_IDF_TARGET_ESP32C3 )
 #define LGFX_I2C_REG_LAYOUT 2
#else
 #define LGFX_I2C_REG_LAYOUT 3
#endif

// Whether the block carries its own clock mux (clk_conf). Where it does, the source is
// forced to XTAL below; the newer chips keep it in PCR / HP_SYS and are left on what the
// driver selected (I2C_CLK_SRC_DEFAULT). Closed list: every chip since has moved it out.
#if defined ( CONFIG_IDF_TARGET_ESP32C2 ) || defined ( CONFIG_IDF_TARGET_ESP32C3 ) || defined ( CONFIG_IDF_TARGET_ESP32S3 ) \
 || defined ( CONFIG_IDF_TARGET_ESP32C5 ) || defined ( CONFIG_IDF_TARGET_ESP32C6 ) || defined ( CONFIG_IDF_TARGET_ESP32H2 )
 #define LGFX_I2C_HAS_CLK_CONF 1
#else
 #define LGFX_I2C_HAS_CLK_CONF 0
#endif

#if !defined ( I2C_ACK_ERR_INT_RAW_M )
 #define I2C_ACK_ERR_INT_RAW_M I2C_NACK_INT_RAW_M
#endif

// From the ESP32-C6 on, some chips carry a low power I2C in addition to the normal ones,
// and SOC_I2C_NUM counts both of them. SOC_HP_I2C_NUM / SOC_LP_I2C_NUM tell them apart,
// but they only exist in recent ESP-IDF, so the chips with a single high power port have
// to be named when they are missing.
#if defined ( SOC_HP_I2C_NUM )
 #define LGFX_HP_I2C_NUM SOC_HP_I2C_NUM
#elif defined ( CONFIG_IDF_TARGET_ESP32C2 ) || defined ( CONFIG_IDF_TARGET_ESP32C5 ) || defined ( CONFIG_IDF_TARGET_ESP32C6 ) || defined ( CONFIG_IDF_TARGET_ESP32C61 )
 #define LGFX_HP_I2C_NUM 1
#else
 #define LGFX_HP_I2C_NUM SOC_I2C_NUM
#endif

// ESP-IDF numbers the low power ports after all the high power ones, so the first low
// power port index is the number of high power ports. ( see i2c_port_t in hal/i2c_types.h )
//
// Bringing a low power port up is left to the ESP-IDF driver: there is no TwoWire for it,
// and the pads reach the peripheral differently depending on the chip ( a fixed LP IO MUX
// function on some, the LP GPIO matrix on others ). The driver already knows which, so it
// is asked to open the bus and the registers are taken over afterwards, exactly as this
// code does for the normal ports.
#if LGFX_LP_I2C_NUM > 0
 #define LGFX_LP_I2C_PORT LGFX_HP_I2C_NUM
 // The default source is the RC oscillator, which drifts with temperature; a crystal
 // derived source keeps the SCL frequency as asked. Which one the chip offers (a divided
 // crystal on some, the crystal itself on others) is probed on the enumeration rather
 // than named, and a chip with neither stays on the driver's default.
 template <typename E> static constexpr auto lp_i2c_sclk_pick(int)  -> decltype(E::LP_I2C_SCLK_XTAL_D2) { return E::LP_I2C_SCLK_XTAL_D2; }
 template <typename E> static constexpr auto lp_i2c_sclk_pick(long) -> decltype(E::LP_I2C_SCLK_XTAL)    { return E::LP_I2C_SCLK_XTAL; }
 template <typename E> static constexpr E    lp_i2c_sclk_pick(...)  { return E::LP_I2C_SCLK_DEFAULT; }
 #define LGFX_LP_I2C_SCLK ( lp_i2c_sclk_pick<soc_periph_lp_i2c_clk_src_t>(0) )
 #include <esp_clk_tree.h>
#endif

// The ports this implementation can drive: the high power ones, plus the low power ones
// when they are supported. This is the bound the port arguments are checked against.
// I2C_NUM_MAX cannot serve there: on an ESP-IDF recent enough to count the low power
// port but too old for the support above, a low power port number would pass the check
// and getDev() would fold it onto a high power port, silently driving that one instead.
// ( SOC_*_NUM carry unsigned suffixes, so the sum is brought back to int for the
//   comparisons against a port number. )
#define LGFX_I2C_PORT_NUM ( (int)( LGFX_HP_I2C_NUM + LGFX_LP_I2C_NUM ) )

    /// True if this port index belongs to the low power I2C.
    static inline bool isLpPort(int i2c_port)
    {
#if LGFX_LP_I2C_NUM > 0
      return i2c_port >= LGFX_LP_I2C_PORT;
#else
      (void)i2c_port;
      return false;
#endif
    }

    /// Hardware FIFO depth of this port. The low power I2C has a shallower FIFO than the
    /// normal one, so this cannot be a single constant for the whole chip.
    /// ESP-IDF 6.0 moved the depths from soc_caps.h (SOC_*) to hal/i2c_ll.h (I2C_LL_*).
    static inline uint32_t getFifoLen(int i2c_port)
    {
#if LGFX_LP_I2C_NUM > 0 && defined ( SOC_LP_I2C_FIFO_LEN )
      if (isLpPort(i2c_port)) { return SOC_LP_I2C_FIFO_LEN; }
#elif LGFX_LP_I2C_NUM > 0 && defined ( I2C_LL_LP_FIFO_LEN )
      if (isLpPort(i2c_port)) { return I2C_LL_LP_FIFO_LEN; }
#elif LGFX_LP_I2C_NUM > 0
      // Falling back to the HP depth would overrun the shallower LP FIFO without any error.
 #error "LP I2C FIFO depth is unknown: neither SOC_LP_I2C_FIFO_LEN nor I2C_LL_LP_FIFO_LEN is defined"
#else
      (void)i2c_port;
#endif
#if defined ( SOC_I2C_FIFO_LEN )
      return SOC_I2C_FIFO_LEN;
#elif defined ( I2C_LL_FIFO_LEN )
      return I2C_LL_FIFO_LEN;
#else
      return 32;
#endif
    }

    /// Clock feeding the SCL divider of this port [Hz].
    /// This is not a property of the chip alone: the low power I2C runs from its own
    /// clock, and on the older chips the normal one follows the CPU frequency.
    static inline uint32_t getSourceClock(int i2c_port)
    {
#if LGFX_LP_I2C_NUM > 0
      if (isLpPort(i2c_port))
      { // Ask the clock tree rather than assuming a figure: which source the low power
        // port runs from is a choice made when the bus is opened, and the two are not
        // the same clock even where they happen to share a nominal frequency.
        uint32_t hz = 0;
        if (ESP_OK == esp_clk_tree_src_get_freq_hz((soc_module_clk_t)LGFX_LP_I2C_SCLK
                    , ESP_CLK_TREE_SRC_FREQ_PRECISION_APPROX, &hz) && hz)
        {
          return hz;
        }
        return 20 * 1000 * 1000;
      }
#else
      (void)i2c_port;
#endif

#if LGFX_I2C_REG_LAYOUT <= 1
      // The source is APB here.
      rtc_cpu_freq_config_t cpu_freq_conf;
      rtc_clk_cpu_freq_get_config(&cpu_freq_conf);
      if (cpu_freq_conf.freq_mhz < 80)
      { // The source follows the CPU frequency here, so it has to be read every time
        // rather than cached when the port is initialized.
        return (cpu_freq_conf.source_freq_mhz * 1000000) / rtc_clk_div_int(cpu_freq_conf.div);
      }
      return 80 * 1000 * 1000;
#else
      // Every other chip runs the port from the crystal: the ones with a clock mux in the
      // block are set to it when the clock is configured, the rest keep the driver's I2C_CLK_SRC_DEFAULT, which is
      // XTAL on all of them. Its rate depends on the part (32 MHz on the ESP32-H2, 26 / 32 /
      // 40 MHz variants of the ESP32-C2, 40 / 48 MHz of the ESP32-C5), so it is read rather
      // than assumed.
      return static_cast<uint32_t>(rtc_clk_xtal_freq_get()) * 1000000u;
#endif
    }

#if !defined ( I2C_CLOCK_SRC_ATOMIC )
  #if __cplusplus <= 201103L
    #define LGFX_PERIPH_MODULE_T periph_module_t
  #else
    #define LGFX_PERIPH_MODULE_T auto
  #endif

    __attribute__ ((unused))
        static LGFX_PERIPH_MODULE_T getPeriphModule(int num)
    {
#if LGFX_HP_I2C_NUM == 1
      return PERIPH_I2C0_MODULE;
#else
      return num == 0 ? PERIPH_I2C0_MODULE : PERIPH_I2C1_MODULE;
#endif
    }

  #undef LGFX_PERIPH_MODULE_T
#endif

    static i2c_dev_t* getDev(int num)
    {
#if LGFX_LP_I2C_NUM > 0
      // The register layout of the low power I2C matches the normal one, which is why
      // ESP-IDF publishes it as an i2c_dev_t as well. Everything below the port lookup
      // therefore works on it unchanged.
      if (isLpPort(num)) { return &LP_I2C; }
#endif
#if LGFX_HP_I2C_NUM == 1
      return &I2C0;
#else
      return num == 0 ? &I2C0 : &I2C1;
#endif
    }

#if LGFX_LP_I2C_NUM > 0
    /// Resets the low power I2C controller. The HP reset cannot do it: i2c_ll_reset_register()
    /// indexes the PCR I2C array by port number on some SoCs (e.g. ESP32-C5), which is out of
    /// range for the LP port, and periph_module_reset() only knows the HP controllers.
    /// The reset register is shared with other LP peripherals, so take the lock as ESP-IDF does.
    static void lp_i2c_periph_reset(int i2c_num)
    {
      PERIPH_RCC_ATOMIC() {
        lp_i2c_ll_reset_register(i2c_num - LGFX_HP_I2C_NUM);
        (void)__DECLARE_RCC_ATOMIC_ENV;
      }
    }
#endif

#if defined ( I2C_CLOCK_SRC_ATOMIC )
    __attribute__ ((unused))
    static void i2c_periph_enable(int i2c_num)
    {
      I2C_RCC_ATOMIC() {
        i2c_ll_enable_bus_clock(i2c_num, true);
        i2c_ll_reset_register(i2c_num);
        (void)__DECLARE_RCC_ATOMIC_ENV;
      }
      I2C_CLOCK_SRC_ATOMIC() {
        i2c_ll_enable_controller_clock(I2C_LL_GET_HW(i2c_num), true);
        (void)__DECLARE_RCC_ATOMIC_ENV;
      }
    }

    __attribute__ ((unused))
    static void i2c_periph_disable(int i2c_num)
    {
      // periph_ll_disable_clk_clear_rst(mod);
      I2C_CLOCK_SRC_ATOMIC() {
        i2c_ll_enable_controller_clock(I2C_LL_GET_HW(i2c_num), false);
        (void)__DECLARE_RCC_ATOMIC_ENV;
      }
      I2C_RCC_ATOMIC() {
        i2c_ll_enable_bus_clock(i2c_num, false);
        (void)__DECLARE_RCC_ATOMIC_ENV;
      }
    }

    __attribute__ ((unused))
    static void i2c_periph_reset(int i2c_num)
    {
#if LGFX_LP_I2C_NUM > 0
      if (isLpPort(i2c_num)) { lp_i2c_periph_reset(i2c_num); return; }
#endif
      I2C_RCC_ATOMIC() {
        i2c_ll_reset_register(i2c_num);
        (void)__DECLARE_RCC_ATOMIC_ENV;
      }
    }
#else
    __attribute__ ((unused))
    static void i2c_periph_enable(int i2c_num)
    {
      auto mod = getPeriphModule(i2c_num);
      periph_module_enable(mod);
    }

    __attribute__ ((unused))
    static void i2c_periph_disable(int i2c_num)
    {
      auto mod = getPeriphModule(i2c_num);
      periph_module_disable(mod);
    }

    __attribute__ ((unused))
    static void i2c_periph_reset(int i2c_num)
    {
#if LGFX_LP_I2C_NUM > 0
      if (isLpPort(i2c_num)) { lp_i2c_periph_reset(i2c_num); return; }
#endif
      auto mod = getPeriphModule(i2c_num);
      periph_module_reset(mod);
    }
#endif

#if LGFX_I2C_REG_LAYOUT <= 1

    static void updateDev(i2c_dev_t* dev)
    {
    }
    static volatile uint32_t* getFifoAddr(int num)
    {
      return (volatile uint32_t*)((num == 0) ? 0x6001301c : 0x6002701c);
    }

    static constexpr int i2c_cmd_start = 0;
    static constexpr int i2c_cmd_write = 1;
    static constexpr int i2c_cmd_read  = 2;
    static constexpr int i2c_cmd_stop  = 3;
    static constexpr int i2c_cmd_end   = 4;

#else

    static void updateDev(i2c_dev_t* dev)
    {
      dev->ctr.conf_upgate = 1;
    }
    static volatile uint32_t* getFifoAddr(int num)
    {
#if LGFX_I2C_REG_LAYOUT == 3
      return &(getDev(num)->data.val);
#else
      return &(getDev(num)->fifo_data.val);
#endif
    }

    static constexpr int i2c_cmd_start = 6;
    static constexpr int i2c_cmd_write = 1;
    static constexpr int i2c_cmd_read  = 3;
    static constexpr int i2c_cmd_stop  = 2;
    static constexpr int i2c_cmd_end   = 4;

#endif

    static constexpr int I2C_7BIT_ADDR_MIN = 0x08;
    static constexpr int I2C_7BIT_ADDR_MAX = 0x77;
    static constexpr int I2C_10BIT_ADDR_MAX = 1023;
    struct i2c_context_t
    {
      enum state_t
      {
        state_disconnect,
        state_write,
        state_read
      };
      cpp::result<state_t, error_t> state;

      SemaphoreHandle_t mtx = nullptr;
      std::atomic<TaskHandle_t> owner { nullptr };

      void lock(uint32_t msec = portMAX_DELAY) {
        if (mtx == nullptr) {
          mtx = xSemaphoreCreateRecursiveMutex();
        }
        xSemaphoreTakeRecursive(mtx, msec);
      }

      void unlock(void) {
        xSemaphoreGiveRecursive(mtx);
      }

      gpio_num_t pin_scl = (gpio_num_t)-1;
      gpio_num_t pin_sda = (gpio_num_t)-1;
      uint8_t wait_ack_stage = 0;   // 0:Not waiting. / 1:Waiting after addressing. / 2:Waiting during data transmission.
      bool check_ack = true;
      bool last_read_acked = false; // the last read ended with an ACK, so the slave still drives SDA for the next byte
      bool initialized = false;
      bool foreign_bus = false;     // the port was already open through the platform driver when init() ran: shared, not owned
      uint32_t freq = 0;

      void save_reg(i2c_dev_t* dev)
      {
        auto reg = (volatile uint32_t*)dev;
#if LGFX_I2C_REG_LAYOUT == 3
        auto fifo_reg = (volatile uint32_t*)(&dev->data);
#else
        auto fifo_reg = (volatile uint32_t*)(&dev->fifo_data);
#endif
        for (size_t i = 0; i < sizeof(_reg_store) >> 2; ++i)
        {
          if (fifo_reg == &reg[i]) { continue; }
          _reg_store[i] = reg[i];
        }
      }

      void load_reg(i2c_dev_t* dev)
      {
        auto reg = (volatile uint32_t*)dev;
#if LGFX_I2C_REG_LAYOUT == 3
        auto fifo_reg = (volatile uint32_t*)(&dev->data);
#else
        auto fifo_reg = (volatile uint32_t*)(&dev->fifo_data);
#endif
        for (size_t i = 0; i < sizeof(_reg_store) >> 2; ++i)
        {
          if (fifo_reg == &reg[i]) { continue; }
          reg[i] = _reg_store[i];
        }
        updateDev(dev);
      }

// A low power port is opened through the ESP-IDF driver even in an Arduino build, where
// the normal ports go through TwoWire, so the handle is needed in both cases.
#if __has_include(<driver/i2c_master.h>) \
 && ( LGFX_LP_I2C_NUM > 0 || !( defined ( ARDUINO ) && __has_include (<Wire.h>) ) )
      i2c_master_bus_handle_t i2c_bus_handle = nullptr;
#endif
    private:
      uint32_t _reg_store[22];
    };
    i2c_context_t i2c_context[I2C_NUM_MAX];

    static inline bool isSoftPort(int i2c_port) { return i2c_port < 0; }

// ------------------------------------------------------------------------
// Software I2C ( soft_i2c.inl ), reached through the negative port numbers.
// pinMode() here puts a pin in open drain output with the latch high and the
// input stage enabled, so a line is driven and released by toggling the latch
// alone; the direction changing default of the fragment is not needed.

#define SOFT_I2C_LINE_LO(pin) gpio_lo(pin)
#define SOFT_I2C_LINE_HI(pin) gpio_hi(pin)
#define SOFT_I2C_LOCK(ctx) do { \
    if ((ctx).lock_handle == nullptr) { (ctx).lock_handle = xSemaphoreCreateMutex(); } \
    xSemaphoreTake((SemaphoreHandle_t)(ctx).lock_handle, portMAX_DELAY); \
  } while (0)
#define SOFT_I2C_UNLOCK(ctx) xSemaphoreGive((SemaphoreHandle_t)(ctx).lock_handle)
#define SOFT_I2C_YIELD() taskYIELD()
#define SOFT_I2C_PIN_VALID(pin) ((size_t)(pin) < GPIO_NUM_MAX)
#define LGFX_INTERNAL_SOFT_I2C
#include "../soft_i2c.inl"

// ------------------------------------------------------------------------

    static void set_pin(i2c_port_t i2c_num, gpio_num_t pin_sda, gpio_num_t pin_scl)
    {
#if LGFX_LP_I2C_NUM > 0 && SOC_RTCIO_PIN_COUNT > 0
      // Callers keep the low power ports away from here, so reaching this point means the
      // pins are wanted for a normal port and any low power routing left on them, possibly
      // by a previous run, has to go. (see gpio::release_lp_pad)
      gpio::release_lp_pad(pin_sda);
      gpio::release_lp_pad(pin_scl);
#endif
#if __has_include(<driver/i2c_master.h>)
      if ((int8_t)pin_sda >= 0) {
        gpio_set_level(pin_sda, true);
#if defined (ESP_IDF_VERSION_VAL) && (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0))
        (void)gpio_iomux_output(pin_sda, PIN_FUNC_GPIO);
#else
        gpio_iomux_out(pin_sda, PIN_FUNC_GPIO, false);
#endif
        gpio_set_direction(pin_sda, GPIO_MODE_INPUT_OUTPUT_OD);
        gpio_set_pull_mode(pin_sda, GPIO_PULLUP_ONLY);
        esp_rom_gpio_connect_out_signal(pin_sda, i2c_periph_signal[i2c_num].sda_out_sig, 0, 0);
        esp_rom_gpio_connect_in_signal(pin_sda, i2c_periph_signal[i2c_num].sda_in_sig, 0);
      }
      if ((int8_t)pin_scl >= 0) {
        gpio_set_level(pin_scl, true);
#if defined (ESP_IDF_VERSION_VAL) && (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0))
        (void)gpio_iomux_output(pin_scl, PIN_FUNC_GPIO);
#else
        gpio_iomux_out(pin_scl, PIN_FUNC_GPIO, false);
#endif
        gpio_set_direction(pin_scl, GPIO_MODE_INPUT_OUTPUT_OD);
        esp_rom_gpio_connect_out_signal(pin_scl, i2c_periph_signal[i2c_num].scl_out_sig, 0, 0);
        esp_rom_gpio_connect_in_signal(pin_scl, i2c_periph_signal[i2c_num].scl_in_sig, 0);
        gpio_set_pull_mode(pin_scl, GPIO_PULLUP_ONLY);
      }
#else
      i2c_set_pin(i2c_num, pin_sda, pin_scl, gpio_pullup_t::GPIO_PULLUP_ENABLE, gpio_pullup_t::GPIO_PULLUP_ENABLE, I2C_MODE_MASTER);
#endif
    }

    static int32_t getRxFifoCount(i2c_dev_t* dev)
    {
#if LGFX_I2C_REG_LAYOUT == 2
      return dev->sr.rx_fifo_cnt;
#elif LGFX_I2C_REG_LAYOUT == 3
      return dev->sr.rxfifo_cnt;
#else
      return dev->status_reg.rx_fifo_cnt;
#endif
    }

    static bool getBusBusy(i2c_dev_t* dev)
    {
#if LGFX_I2C_REG_LAYOUT >= 2
      return dev->sr.bus_busy;
#else
      return dev->status_reg.bus_busy;
#endif
    }

    static void i2c_set_cmd(i2c_dev_t* dev, uint8_t index, uint8_t op_code, uint8_t byte_num, bool flg_nack = false, bool check_ack = true)
    {
/*
      typeof(dev->command[0]) cmd;
      cmd.val = 0;
      cmd.ack_en = (op_code == i2c_cmd_write || op_code == i2c_cmd_stop);
      cmd.byte_num = byte_num;
      cmd.op_code = op_code;
      dev->command[index].val = cmd.val;
*/
      uint32_t cmd_val = byte_num
                       | ((check_ack && (op_code == i2c_cmd_write || op_code == i2c_cmd_stop)) ? 0x100 : 0)
                       | (op_code << 11);
      if (flg_nack && op_code == i2c_cmd_read) {
        cmd_val |= (1 << 10); // ACK_VALUE (set NACK)
      }
#if defined (CONFIG_IDF_TARGET_ESP32S3)
 #if (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 3) && ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5, 1, 0)) \
  || (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 1, 1) && ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5, 2, 0)) \
  || (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 2, 0))
      (&dev->comd[0])[index].val = cmd_val;
 #else
      (&dev->comd0)[index].val = cmd_val;
 #endif
#else
      dev->command[index].val = cmd_val;
#endif
    }

// Without driver/lp_io.h, a chip that routes LP I2C through the LP GPIO matrix keeps the pads
// on the LP side, as before.
#if LGFX_LP_I2C_NUM > 0 && SOC_RTCIO_INPUT_OUTPUT_SUPPORTED \
 && (!(defined ( SOC_LP_GPIO_MATRIX_SUPPORTED ) && SOC_LP_GPIO_MATRIX_SUPPORTED) || defined ( LGFX_LP_GPIO_MATRIX ))
 #define LGFX_LP_I2C_LEND_PADS 1
    /// Whether the ESP-IDF driver accepts these pins for the low power port.
    static bool lp_pads_accepted(const gpio_num_t sda, const gpio_num_t scl)
    {
      if (!rtc_gpio_is_valid_gpio(sda) || !rtc_gpio_is_valid_gpio(scl)) { return false; }
 #if !defined ( LGFX_LP_GPIO_MATRIX ) && defined ( LP_I2C_SDA_IOMUX_PAD ) && defined ( LP_I2C_SCL_IOMUX_PAD )
      // Without the LP GPIO matrix the controller reaches one fixed pair only.
      if (sda != LP_I2C_SDA_IOMUX_PAD || scl != LP_I2C_SCL_IOMUX_PAD) { return false; }
 #endif
      return true;
    }

    /// Hands the pads of an open low power port back to the low power I2C controller after
    /// i2c_stop() borrowed them. Same steps as the ESP-IDF LP pin setup, ordered like init():
    /// releasing the pads also turned their LP IO clock off, and SDA must not become LP IO
    /// before its latch is high, or the bus would see a false START.
    static void lp_pads_return(const int i2c_port, const gpio_num_t sda, const gpio_num_t scl)
    {
      rtc_gpio_init(scl);  // turns the LP IO clock back on for the registers below
      rtc_gpio_set_direction(sda, RTC_GPIO_MODE_INPUT_OUTPUT_OD);
      rtc_gpio_set_direction(scl, RTC_GPIO_MODE_INPUT_OUTPUT_OD);
      rtc_gpio_pulldown_dis(sda);
      rtc_gpio_pulldown_dis(scl);
      rtc_gpio_pullup_en(sda);
      rtc_gpio_pullup_en(scl);
      rtc_gpio_set_level(sda, 1);
      rtc_gpio_set_level(scl, 1);
      rtc_gpio_init(sda);
 #if defined ( LGFX_LP_GPIO_MATRIX )
      // The LP IO function selected above is the LP GPIO matrix: route the controller through it.
      const auto& sig = i2c_periph_signal[i2c_port];
      lp_gpio_connect_out_signal(sda, sig.sda_out_sig, false, false);
      lp_gpio_connect_in_signal(sda, sig.sda_in_sig, false);
      lp_gpio_connect_out_signal(scl, sig.scl_out_sig, false, false);
      lp_gpio_connect_in_signal(scl, sig.scl_in_sig, false);
 #else
      rtc_gpio_iomux_func_sel(sda, i2c_periph_signal[i2c_port].iomux_func);
      rtc_gpio_iomux_func_sel(scl, i2c_periph_signal[i2c_port].iomux_func);
 #endif
    }
#endif

    static void i2c_stop(int i2c_port)
    {
      static constexpr int I2C_CLR_BUS_HALF_PERIOD_US = 2;
      static constexpr int I2C_CLR_BUS_SCL_NUM        = 9;

      gpio_num_t sda_io = i2c_context[i2c_port].pin_sda;
      gpio_num_t scl_io = i2c_context[i2c_port].pin_scl;
      gpio::pin_backup_t backup_pins[] = { sda_io, scl_io };

#if defined ( LGFX_LP_I2C_LEND_PADS )
      // The pads of an open low power port are routed through the low power IO domain, out of
      // reach of the GPIO writes below: lend them to the normal GPIO while the bus is cleared.
      const bool lp_lent = isLpPort(i2c_port) && (i2c_context[i2c_port].i2c_bus_handle != nullptr);
      if (lp_lent)
      {
        gpio::release_lp_pad(sda_io);
        gpio::release_lp_pad(scl_io);
        pinMode(sda_io, pin_mode_t::input_pullup);  // selects the GPIO function of the pads
        pinMode(scl_io, pin_mode_t::input_pullup);
      }
#endif

      gpio_set_level(sda_io, 1);
      gpio_set_direction(sda_io, GPIO_MODE_INPUT_OUTPUT_OD);

      gpio_set_level(scl_io, 1);
      gpio_set_direction(scl_io, GPIO_MODE_OUTPUT_OD);
      delayMicroseconds(I2C_CLR_BUS_HALF_PERIOD_US);

      // SDAがHIGHになるまでSTOP送出を繰り返す。;
      int i = 0;
      do
      {
        gpio_set_level(scl_io, 0);
        delayMicroseconds(I2C_CLR_BUS_HALF_PERIOD_US);
        gpio_set_level(sda_io, 0);
        delayMicroseconds(I2C_CLR_BUS_HALF_PERIOD_US);
        gpio_set_level(scl_io, 1);
        delayMicroseconds(I2C_CLR_BUS_HALF_PERIOD_US);
        gpio_set_level(sda_io, 1);
        delayMicroseconds(I2C_CLR_BUS_HALF_PERIOD_US);
      } while (!gpio_get_level(sda_io) && (i++ < I2C_CLR_BUS_SCL_NUM));

#if !defined (CONFIG_IDF_TARGET_ESP32C2) && !defined (CONFIG_IDF_TARGET_ESP32C3)
/// ESP32C3で periph_module_reset を使用すると以後通信不能になる問題が起きたため分岐;
      i2c_periph_reset(i2c_port);
#endif
      for (auto &bup : backup_pins) { bup.restore(); }
#if defined ( LGFX_LP_I2C_LEND_PADS )
      if (lp_lent) { lp_pads_return(i2c_port, sda_io, scl_io); }
#endif
    }

    /// Minimum time a transfer may stall (clock stretching or a wedged bus)
    /// before it is given up on; 25ms covers the SMBus Tlow:sext ceiling.
    /// NACK handling does not depend on this limit.
    static constexpr uint32_t i2c_stall_limit_us = 25000;

    static cpp::result<void, error_t> i2c_wait(int i2c_port, bool flg_stop = false)
    {
      bool hw_stopped = false;
      if (flg_stop == false && i2c_context[i2c_port].state.has_error()) { return cpp::fail(i2c_context[i2c_port].state.error()); }
      cpp::result<void, error_t> res = {};
      if (i2c_context[i2c_port].state == i2c_context_t::state_disconnect) { return res; }
      auto dev = getDev(i2c_port);
      typeof(dev->int_raw) int_raw;
      // Always initialize: the branch below reads it even when the ACK-wait stage is skipped
      int_raw.val = dev->int_raw.val;
      static constexpr uint32_t intmask = I2C_ACK_ERR_INT_RAW_M | I2C_TIME_OUT_INT_RAW_M | I2C_END_DETECT_INT_RAW_M | I2C_ARBITRATION_LOST_INT_RAW_M;

      if (i2c_context[i2c_port].wait_ack_stage)
      {
        {
          uint32_t start_us = lgfx::micros();
          uint32_t us;
#if LGFX_I2C_REG_LAYOUT == 2
          uint32_t us_limit = (dev->scl_high_period.period + dev->scl_low_period.period + 16 ) * (1 + dev->sr.tx_fifo_cnt);
#elif LGFX_I2C_REG_LAYOUT == 3
          uint32_t us_limit = (dev->scl_high_period.scl_high_period + dev->scl_low_period.scl_low_period + 16 ) * (1 + dev->sr.txfifo_cnt);
#else
          uint32_t us_limit = (dev->scl_high_period.period + dev->scl_low_period.period + 16 ) * (1 + dev->status_reg.tx_fifo_cnt);
#endif
          us_limit += i2c_stall_limit_us;

          do
          {
            taskYIELD();
            us = lgfx::micros() - start_us;
            int_raw.val = dev->int_raw.val;
          } while ((!(int_raw.val & intmask)) && (us <= us_limit));
        }
        int_raw.val = dev->int_raw.val;
        // Sampled before the flags are cleared: on a NACK the controller may already have
        // finished its STOP, and that completion event would otherwise be thrown away here.
        bool trans_done = int_raw.val & I2C_TRANS_COMPLETE_INT_RAW_M;

        dev->int_clr.val = int_raw.val;
        // A timeout or lost arbitration is fatal even when END is also set.
        if (int_raw.val & (I2C_TIME_OUT_INT_RAW_M | I2C_ARBITRATION_LOST_INT_RAW_M))
        {
          res = cpp::fail(error_t::connection_lost);
          i2c_context[i2c_port].state = cpp::fail(error_t::connection_lost);
        }
        else
#if LGFX_I2C_REG_LAYOUT == 0
        if (!int_raw.end_detect || int_raw.ack_err)
#elif LGFX_I2C_REG_LAYOUT == 3
        if (!int_raw.end_detect_int_raw || int_raw.nack_int_raw)
#else
        if (!int_raw.end_detect || int_raw.nack)
#endif
        {
          res = cpp::fail(error_t::connection_lost);
          i2c_context[i2c_port].state = cpp::fail(error_t::connection_lost);
        }
        i2c_context[i2c_port].wait_ack_stage = 0;

        // On a NACK the controller finishes the transaction with a STOP of its own
        // (the NACK interrupt fires while it is still on the bus). Taking the pins over
        // at that moment mangles that STOP and some slaves never accept a START again,
        // so let it complete: bus idle plus TRANS_COMPLETE means a STOP has been sent.
        if (res.has_error() && (int_raw.val & I2C_ACK_ERR_INT_RAW_M)
         && !(int_raw.val & (I2C_TIME_OUT_INT_RAW_M | I2C_ARBITRATION_LOST_INT_RAW_M)))
        {
          // Bound: what the STOP itself takes by the configured registers (one period to
          // release the lines, stop setup, stop hold), doubled, clamped to 50us..2ms.
#if LGFX_I2C_REG_LAYOUT == 3
          uint32_t stop_ticks = dev->scl_high_period.scl_high_period + dev->scl_high_period.scl_wait_high_period + dev->scl_low_period.scl_low_period
                              + dev->scl_stop_setup.scl_stop_setup_time + dev->scl_stop_hold.scl_stop_hold_time;
#elif defined ( I2C_SCL_WAIT_HIGH_PERIOD )
          uint32_t stop_ticks = dev->scl_high_period.period + dev->scl_high_period.scl_wait_high_period + dev->scl_low_period.period
                              + dev->scl_stop_setup.time + dev->scl_stop_hold.time;
#else
          uint32_t stop_ticks = dev->scl_high_period.period + dev->scl_low_period.period
                              + dev->scl_stop_setup.time + dev->scl_stop_hold.time;
#endif
          uint32_t limit_us = (uint32_t)(((uint64_t)stop_ticks * 2u * 1000000u) / getSourceClock(i2c_port));
          limit_us = std::min<uint32_t>(2000u, std::max<uint32_t>(50u, limit_us));
          uint32_t start_us = lgfx::micros();
          for (;;)
          {
            if (!getBusBusy(dev) && (trans_done || (dev->int_raw.val & I2C_TRANS_COMPLETE_INT_RAW_M)))
            {
              hw_stopped = true;
              break;
            }
            if (lgfx::micros() - start_us >= limit_us) { break; }
            taskYIELD();
          }
        }
      }

      if (flg_stop || res.has_error())
      {
        // A read is normally closed by i2c_stop(), which ends it with a STOP driven through the
        // GPIO. On a low power port the controller sends that STOP instead: i2c_stop() would
        // first have to take its pads from the low power IO domain and hand them back after.
        const bool force_stop_read = (i2c_context[i2c_port].state == i2c_context_t::state_read) && !isLpPort(i2c_port);
        // After an error the peripheral may already be force-stopped; a normal STOP command then
        // never raises the completion interrupt and waits until the timeout, so take the force-stop path
#if LGFX_I2C_REG_LAYOUT == 3
        if (res.has_error() || i2c_context[i2c_port].state.has_error() || force_stop_read || !int_raw.end_detect_int_raw)
#else
        if (res.has_error() || i2c_context[i2c_port].state.has_error() || force_stop_read || !int_raw.end_detect)
#endif
        { // force stop
          // If state already holds an error, the bus was stopped where it was detected; do not stop
          // again (an error in res was detected in this call and is not stopped yet)
          if (!hw_stopped && (res.has_error() || !i2c_context[i2c_port].state.has_error()))
          {
            i2c_stop(i2c_port);
          }
        }
        else
        {
          // A read that ended with an ACK leaves the slave driving SDA for the next byte, so the
          // controller's STOP cannot be formed. On the low power port, which closes reads with
          // that STOP, clock one more byte and NACK it first to make the slave release SDA.
          // The slave prepared that byte when it received the ACK, so what this does to its read
          // pointer or FIFO is up to the slave, as with any other way of ending the read here: one
          // that commits the byte only once it is fully sent loses it.
          // The NACK is sent by the controller, so it does not set the ACK error checked below.
          const bool nack_before_stop = isLpPort(i2c_port)
                                     && (i2c_context[i2c_port].state == i2c_context_t::state_read)
                                     && i2c_context[i2c_port].last_read_acked;
          uint8_t cmd_idx = 0;
          if (nack_before_stop) { i2c_set_cmd(dev, cmd_idx++, i2c_cmd_read, 1, true); }
          i2c_set_cmd(dev, cmd_idx++, i2c_cmd_stop, 0, false, i2c_context[i2c_port].check_ack);
          i2c_set_cmd(dev, cmd_idx, i2c_cmd_end, 0);
          // Wake only on events that end the STOP; a NACK is evaluated after it completes.
          static constexpr uint32_t intmask_ = I2C_TIME_OUT_INT_RAW_M | I2C_ARBITRATION_LOST_INT_RAW_M | I2C_TRANS_COMPLETE_INT_RAW_M;
          updateDev(dev);
          dev->int_clr.val = intmask_ | I2C_ACK_ERR_INT_RAW_M | I2C_END_DETECT_INT_RAW_M;
          dev->ctr.trans_start = 1;
          uint32_t ms = lgfx::millis();
          taskYIELD();
          while (!(dev->int_raw.val & intmask_) && ((millis() - ms) < (i2c_stall_limit_us / 1000))) { taskYIELD(); }
          // A STOP that did not complete leaves the bus in an unknown state:
          // recover it and refuse further use of this transaction.
          {
            uint32_t stop_raw = dev->int_raw.val;
            if (res.has_value()
             && ((stop_raw & (I2C_TIME_OUT_INT_RAW_M | I2C_ARBITRATION_LOST_INT_RAW_M))
              || !(stop_raw & I2C_TRANS_COMPLETE_INT_RAW_M)))
            {
              res = cpp::fail(error_t::connection_lost);
              i2c_context[i2c_port].state = cpp::fail(error_t::connection_lost);
              i2c_stop(i2c_port);
            }
          }
          if (nack_before_stop)
          { // Discard the extra byte so the next read does not pick it up from the RX FIFO.
            // This also runs after a failed STOP; the FIFO is then already empty if i2c_stop() reset the peripheral.
            auto fifo_addr = getFifoAddr(i2c_port);
            while (getRxFifoCount(dev)) { (void)*fifo_addr; }
          }
          i2c_context[i2c_port].last_read_acked = false;
#if LGFX_I2C_REG_LAYOUT == 0
          if (res.has_value() && dev->int_raw.ack_err)
#elif LGFX_I2C_REG_LAYOUT == 3
          if (res.has_value() && dev->int_raw.nack_int_raw)
#else
          if (res.has_value() && dev->int_raw.nack)
#endif
          { // The STOP completed but a byte went unacknowledged.
            res = cpp::fail(error_t::connection_lost);
            i2c_context[i2c_port].state = cpp::fail(error_t::connection_lost);
          }
          //ESP_LOGI("LGFX", "I2C stop");
        }
        // Leave no completion event behind: on a shared port the platform driver enables
        // its interrupts without clearing the raw flags first, so a stale one would fire
        // as soon as its next transfer starts.
        dev->int_clr.val = 0x1FFFF;
        i2c_context[i2c_port].load_reg(dev);
        if (res)
        {
          i2c_context[i2c_port].state = i2c_context_t::state_t::state_disconnect;
        }
        // Error cleanup may leave state as an error; ownership still ends here.
        i2c_context[i2c_port].owner.store(nullptr);
        i2c_context[i2c_port].unlock();
      }
      return res;
    }

    cpp::result<void, error_t> release(int i2c_port)
    {
      if (isSoftPort(i2c_port)) { return soft_i2c_release(i2c_port); }
      if (i2c_port >= LGFX_I2C_PORT_NUM) { return cpp::fail(error_t::invalid_arg); }
      if (i2c_context[i2c_port].initialized)
      {
        i2c_context[i2c_port].initialized = false;
        if (i2c_context[i2c_port].foreign_bus)
        { // Nothing was acquired: the bus and its pins belong to the platform driver.
          i2c_context[i2c_port].foreign_bus = false;
          return {};
        }
#if LGFX_LP_I2C_NUM > 0
        if (isLpPort(i2c_port))
        { // Opened through the ESP-IDF driver in init(), so it is closed the same way.
          auto bus_handle = i2c_context[i2c_port].i2c_bus_handle;
          if (bus_handle) {
            i2c_context[i2c_port].i2c_bus_handle = nullptr;
            i2c_del_master_bus(bus_handle);
          }
 #if SOC_RTCIO_PIN_COUNT > 0
          // The pins have to be handed back explicitly: their routing lives in the low
          // power domain and would otherwise outlive this program, leaving them unusable
          // from a normal port even after a reset. (see gpio::release_lp_pad)
          gpio::release_lp_pad(i2c_context[i2c_port].pin_sda);
          gpio::release_lp_pad(i2c_context[i2c_port].pin_scl);
 #endif
        }
        else
#endif
        {
#if defined ( ARDUINO ) && __has_include (<Wire.h>) && defined ( ESP_IDF_VERSION_VAL )
 #if defined ( LGFX_TWOWIRE_HAS_END )
  #if LGFX_HP_I2C_NUM == 1
        auto twowire = &Wire;
  #else
        auto twowire = ((i2c_port == 0) ? &Wire : &Wire1);
  #endif
        twowire->end();
 #endif
#elif __has_include(<driver/i2c_master.h>)
        auto bus_handle = i2c_context[i2c_port].i2c_bus_handle;
        if (bus_handle) {
          i2c_context[i2c_port].i2c_bus_handle = nullptr;
          i2c_del_master_bus(bus_handle);
        }
#else
        i2c_periph_disable(i2c_port);
#endif
        }
        if ((int)i2c_context[i2c_port].pin_scl >= 0)
        {
          pinMode(i2c_context[i2c_port].pin_scl, pin_mode_t::input_pullup);
        }
        if ((int)i2c_context[i2c_port].pin_sda >= 0)
        {
          pinMode(i2c_context[i2c_port].pin_sda, pin_mode_t::input_pullup);
        }
      }

      return {};
    }

    cpp::result<void, error_t> setPins(int i2c_port, int pin_sda, int pin_scl)
    {
      if (((uint32_t)pin_scl >= GPIO_NUM_MAX)
       || ((uint32_t)pin_sda >= GPIO_NUM_MAX))
      {
        return cpp::fail(error_t::invalid_arg);
      }
      if (isSoftPort(i2c_port)) { return soft_i2c_setPins(i2c_port, pin_sda, pin_scl); }
      if (i2c_port >= LGFX_I2C_PORT_NUM) { return cpp::fail(error_t::invalid_arg); }

      if (i2c_context[i2c_port].initialized
       && i2c_context[i2c_port].pin_scl == (gpio_num_t)pin_scl
       && i2c_context[i2c_port].pin_sda == (gpio_num_t)pin_sda
      )
      {
        return {};
      }

      release(i2c_port).has_value();
      i2c_context[i2c_port].pin_scl = (gpio_num_t)pin_scl;
      i2c_context[i2c_port].pin_sda = (gpio_num_t)pin_sda;
#if LGFX_LP_I2C_NUM > 0
      // The TwoWire instances belong to the normal ports; a low power port has none,
      // and handing these pins to one would redirect that port to them.
      if (isLpPort(i2c_port)) { return {}; }
#endif
#if defined ( ARDUINO ) && __has_include (<Wire.h>)
 #if defined ( ESP_IDF_VERSION_VAL )
  #if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(3, 3, 0)
   #define USE_TWOWIRE_SETPINS
  #endif
 #endif
 #if defined ( USE_TWOWIRE_SETPINS )

#if LGFX_HP_I2C_NUM == 1
      auto twowire = &Wire;
#else
      auto twowire = ((i2c_port == 0) ? &Wire : &Wire1);
#endif
      twowire->setPins(pin_sda, pin_scl);
 #endif
#endif
      return {};
    }

    cpp::result<int, error_t> getPinSDA(int i2c_port)
    {
      if (isSoftPort(i2c_port)) { return soft_i2c_getPinSDA(i2c_port); }
      if (i2c_port >= LGFX_I2C_PORT_NUM) { return cpp::fail(error_t::invalid_arg); }
      return i2c_context[i2c_port].pin_sda;
    }

    cpp::result<int, error_t> getPinSCL(int i2c_port)
    {
      if (isSoftPort(i2c_port)) { return soft_i2c_getPinSCL(i2c_port); }
      if (i2c_port >= LGFX_I2C_PORT_NUM) { return cpp::fail(error_t::invalid_arg); }
      return i2c_context[i2c_port].pin_scl;
    }

    bool isInitialized(int i2c_port)
    {
      if (isSoftPort(i2c_port)) { return soft_i2c_valid_port(i2c_port) && soft_i2c_ctx(i2c_port).initialized; }
      if (i2c_port >= LGFX_I2C_PORT_NUM) { return false; }
      return i2c_context[i2c_port].initialized;
    }

    cpp::result<void, error_t> init(int i2c_port)
    {
      if (isSoftPort(i2c_port))
      {
#if LGFX_LP_I2C_NUM > 0 && SOC_RTCIO_PIN_COUNT > 0
        if (soft_i2c_valid_port(i2c_port))
        { // Low-power port routing survives a reset, so a pin used as an LP port by
          // the previous run must also be released when it is reclaimed as a soft
          // port. (see gpio::release_lp_pad)
          auto& ctx = soft_i2c_ctx(i2c_port);
          gpio::release_lp_pad(ctx.pin_sda);
          gpio::release_lp_pad(ctx.pin_scl);
        }
#endif
        return soft_i2c_init(i2c_port);
      }
      if (i2c_port >= LGFX_I2C_PORT_NUM) { return cpp::fail(error_t::invalid_arg); }
      gpio_num_t pin_sda = i2c_context[i2c_port].pin_sda;
      gpio_num_t pin_scl = i2c_context[i2c_port].pin_scl;
      if (((uint32_t)pin_scl >= GPIO_NUM_MAX)
       || ((uint32_t)pin_sda >= GPIO_NUM_MAX))
      {
        return cpp::fail(error_t::invalid_arg);
      }

      if (i2c_context[i2c_port].initialized)
      {
        release(i2c_port);
      }

      // A port the application already opened through the platform driver (TwoWire, or an
      // ESP-IDF i2c_master bus) is shared rather than taken over: nothing is reset or
      // acquired here, each transaction applies our configuration and endTransaction()
      // puts the driver's back, so transfers from both sides can alternate. What sharing
      // does not cover: the two sides are not serialized against each other (the
      // application must not run them concurrently), both must use the same pins, and
      // only the synchronous ESP-IDF API is compatible (its interrupts are off between
      // transfers). release() then only drops the flag.
      bool foreign = false;
#if defined ( ARDUINO ) && __has_include (<Wire.h>)
 #if defined ( USE_TWOWIRE_SETPINS ) && defined ( ESP_ARDUINO_VERSION_VAL ) && ( ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(2, 0, 1) )
      foreign = i2cIsInit(i2c_port);   // present from core 2.0.1
 #endif
#elif __has_include(<driver/i2c_master.h>) && (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 3, 2))
      { // Asking for the handle is the only non-destructive way to learn whether the port
        // is open (a failing i2c_new_master_bus() unroutes the pins of the existing bus),
        // but it logs an error when the port is free, which is the normal case here.
        i2c_master_bus_handle_t existing = nullptr;
        auto level = esp_log_level_get("i2c.master");
        esp_log_level_set("i2c.master", ESP_LOG_NONE);
        bool occupied = (ESP_OK == i2c_master_get_bus_handle(i2c_port, &existing));
        esp_log_level_set("i2c.master", level);
        // Occupied without a master handle means a slave driver owns the port (only
        // detectable when no master bus was ever created on it: the driver keeps the last
        // master handle after deleting the bus).
        if (occupied && existing == nullptr) { return cpp::fail(error_t::invalid_arg); }
        foreign = occupied;
      }
#endif
      if (foreign)
      {
#if LGFX_LP_I2C_NUM > 0
        if (isLpPort(i2c_port)) { return cpp::fail(error_t::invalid_arg); }  // a low power port is not shared
#endif
        i2c_context[i2c_port].foreign_bus = true;
        i2c_context[i2c_port].initialized = true;
        // The pins stay as the driver configured them (routing, pull-ups): they are not
        // touched here nor per transaction, which is why both sides must use the same pins.
        i2c_context[i2c_port].save_reg(getDev(i2c_port));
        return {};
      }

#if defined ( LGFX_LP_I2C_LEND_PADS )
      if (isLpPort(i2c_port))
      {
        // Refuse the pins the driver would refuse, before any pin is touched: otherwise the steps
        // below set them to GPIO and move them to the LP side, and the failure path moves them back,
        // which loses the routing they had (HP or LP).
        if (!lp_pads_accepted(pin_sda, pin_scl)) { return cpp::fail(error_t::invalid_arg); }
        // The routing of a previous run survives a reset and keeps the bus clearing below off
        // the pads, while a peripheral cut off inside a byte may still hold SDA. The pads are
        // routed to the controller again below. (see gpio::release_lp_pad)
        gpio::release_lp_pad(pin_sda);
        gpio::release_lp_pad(pin_scl);
        pinMode(pin_sda, pin_mode_t::input_pullup);  // selects the GPIO function of the pads
        pinMode(pin_scl, pin_mode_t::input_pullup);
      }
#endif
      i2c_stop(i2c_port);

#if LGFX_LP_I2C_NUM > 0
      if (isLpPort(i2c_port))
      {
 #if SOC_RTCIO_INPUT_OUTPUT_SUPPORTED
        // The driver enables the open-drain output before it hands the pad to the peripheral, so
        // a low output latch (the reset default) pulls SDA low for a few microseconds. On the bus
        // that is a START + STOP without an address, after which some MCU based slaves do not
        // answer for about 0.6 ms. Raise the latches first, in open-drain mode so that SDA is not
        // driven high. rtc_gpio_init() turns on the LP IO clock these registers need; SCL takes it
        // because SDA must not become LP IO until they are set. A low on SCL alone is harmless.
        const bool lp_pads = rtc_gpio_is_valid_gpio(pin_sda) && rtc_gpio_is_valid_gpio(pin_scl);
        if (lp_pads)
        {
          rtc_gpio_init(pin_scl);
          rtc_gpio_set_direction(pin_sda, RTC_GPIO_MODE_INPUT_OUTPUT_OD);
          rtc_gpio_set_direction(pin_scl, RTC_GPIO_MODE_INPUT_OUTPUT_OD);
          rtc_gpio_set_level(pin_sda, 1);
          rtc_gpio_set_level(pin_scl, 1);
          rtc_gpio_init(pin_sda);
        }
 #endif
        i2c_master_bus_config_t bus_config;
        memset(&bus_config, 0, sizeof(i2c_master_bus_config_t));
        bus_config.i2c_port = i2c_port;
        bus_config.sda_io_num = pin_sda;
        bus_config.scl_io_num = pin_scl;
        bus_config.lp_source_clk = LGFX_LP_I2C_SCLK;
        bus_config.glitch_ignore_cnt = 7;
        bus_config.flags.enable_internal_pullup = true;
        bus_config.intr_priority = 1;

        i2c_master_bus_handle_t bus_handle = nullptr;
        if (ESP_OK != i2c_new_master_bus(&bus_config, &bus_handle))
        { // The pins of the low power port are constrained: they have to be LP IO, and on
          // the chips without an LP GPIO matrix they are a fixed pair.
 #if SOC_RTCIO_INPUT_OUTPUT_SUPPORTED
          if (lp_pads)
          {
            gpio::release_lp_pad(pin_sda);
            gpio::release_lp_pad(pin_scl);
          }
 #endif
          return cpp::fail(error_t::invalid_arg);
        }
        i2c_context[i2c_port].i2c_bus_handle = bus_handle;
        i2c_context[i2c_port].initialized = true;

        // The pads are already routed to the peripheral by the call above, and they do not
        // go through the normal GPIO matrix that set_pin() drives, so it is not called.
        i2c_context[i2c_port].save_reg(getDev(i2c_port));
        return {};
      }
#endif

#if defined ( ARDUINO ) && __has_include (<Wire.h>)
#if LGFX_HP_I2C_NUM == 1
      auto twowire = &Wire;
#else
      auto twowire = ((i2c_port == 0) ? &Wire : &Wire1);
#endif
 #if defined ( USE_TWOWIRE_SETPINS )
      twowire->begin();
 #else
      twowire->begin((int)pin_sda, (int)pin_scl);
 #endif
#elif __has_include(<driver/i2c_master.h>)
      i2c_master_bus_handle_t bus_handle = nullptr;
      i2c_master_bus_config_t bus_config;
      memset(&bus_config, 0, sizeof(i2c_master_bus_config_t));
      bus_config.i2c_port = i2c_port;
      bus_config.sda_io_num = pin_sda;
      bus_config.scl_io_num = pin_scl;
      bus_config.clk_source = I2C_CLK_SRC_DEFAULT;
      bus_config.glitch_ignore_cnt = 7;
      bus_config.flags.enable_internal_pullup = true;
      bus_config.intr_priority = 1;

      if (ESP_OK != i2c_new_master_bus(&bus_config, &bus_handle))
      {
#if (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 3, 2))
        // The port was free a moment ago, so the driver could not be set up.
        return cpp::fail(error_t::invalid_arg);
#else
        // No way to tell a held port from a setup failure here: keep driving the
        // controller directly.
        bus_handle = nullptr;
#endif
      }
      i2c_context[i2c_port].i2c_bus_handle = bus_handle;
#else
      i2c_periph_enable(i2c_port);
#endif

      i2c_context[i2c_port].initialized = true;
      auto dev = getDev(i2c_port);
      set_pin((i2c_port_t)i2c_port, pin_sda, pin_scl);
      i2c_context[i2c_port].save_reg(dev);

      return {};
    }

    cpp::result<void, error_t> init(int i2c_port, int pin_sda, int pin_scl)
    {
      auto res = setPins(i2c_port, pin_sda, pin_scl);
      if (res.has_value())
      {
        return init(i2c_port);
      }
      return res;
    }

    cpp::result<void, error_t> restart(int i2c_port, int i2c_addr, uint32_t freq, bool read)
    {
      if (isSoftPort(i2c_port)) { return soft_i2c_restart(i2c_port, i2c_addr, freq, read); }
      if (i2c_port >= LGFX_I2C_PORT_NUM) { return cpp::fail(error_t::invalid_arg); }
      if (i2c_context[i2c_port].owner.load() != xTaskGetCurrentTaskHandle())
      { return cpp::fail(error_t::mode_mismatch); }
      if (i2c_addr < I2C_7BIT_ADDR_MIN || i2c_addr > I2C_10BIT_ADDR_MAX) return cpp::fail(error_t::invalid_arg);

      auto res = i2c_wait(i2c_port);
      if (res.has_error()) return res;

// ESP_LOGI("LGFX", "i2c::restart : port:%d / addr:%02x / freq:%d / rw:%d", i2c_port, i2c_addr, freq, read);

      auto dev = getDev(i2c_port);

      auto fifo_addr = getFifoAddr(i2c_port);
      i2c_set_cmd(dev, 0, i2c_cmd_start, 0);
      i2c_set_cmd(dev, 2, i2c_cmd_end, 0);
      if (i2c_addr <= I2C_7BIT_ADDR_MAX)
      { // 7bitアドレスの場合;
        *fifo_addr = i2c_addr << 1 | (read ? I2C_MASTER_READ : I2C_MASTER_WRITE);
        i2c_set_cmd(dev, 1, i2c_cmd_write, 1, false, i2c_context[i2c_port].check_ack);
      }
      else
      { // 10bitアドレスの場合;
        *fifo_addr = 0xF0 | (i2c_addr>>8)<<1 | I2C_MASTER_WRITE;
        *fifo_addr =         i2c_addr;
        i2c_set_cmd(dev, 1, i2c_cmd_write, 2, false, i2c_context[i2c_port].check_ack);
        if (read)
        { // 10bitアドレスのread要求の場合;
          *fifo_addr = 0xF0 | (i2c_addr>>8)<<1 | I2C_MASTER_READ;
          i2c_set_cmd(dev, 2, i2c_cmd_start, 0);
          i2c_set_cmd(dev, 3, i2c_cmd_read, 1);
          i2c_set_cmd(dev, 4, i2c_cmd_end, 0);
        }
      }

      if (i2c_context[i2c_port].state == i2c_context_t::state_disconnect || i2c_context[i2c_port].freq != freq)
      {
        i2c_context[i2c_port].freq = freq;
        static constexpr uint32_t MIN_I2C_CYCLE = 35;
        // The timing fields are 14 / 10 bits wide on ESP32 and ESP32-S2 but only 9 bits (7 for
        // the high wait) on the later chips, and a bitfield drops the upper bits instead of
        // saturating. Keep the cycle short enough that both SCL halves fit in their fields.
        static constexpr uint32_t MAX_I2C_CYCLE = (I2C_SCL_LOW_PERIOD_V < 16379u) ? (I2C_SCL_LOW_PERIOD_V << 1) + 9 : 32767u;
        uint32_t src_clock = getSourceClock(i2c_port);

        auto cycle = std::min<uint32_t>(MAX_I2C_CYCLE, std::max(MIN_I2C_CYCLE, (src_clock / (freq + 1) + 1)));
        freq = src_clock / cycle;

#if defined (CONFIG_IDF_TARGET_ESP32S2)
        dev->ctr.ref_always_on = 1;
#endif

#if defined ( I2C_FILTER_CFG_REG )
        // Input glitch filter: pulses shorter than the threshold (source clock cycles) are ignored.
        // With a threshold of 0, on ESP32-C61 with a device whose ACK only reaches about half of VDD,
        // the controller detected a STOP right after the ACK and left the command list. ESP-IDF also
        // enables a threshold. The filter delay can lengthen the SCL high time when it approaches the
        // SCL wait-high period (about 1/8 of the bit period with the register layout of ESP32-C61 and
        // similar chips); about 1/16 of the bit period keeps that small. The filter stays disabled for
        // bit periods of 64 source clock cycles or less (e.g. 400 kHz on an LP I2C port).
        uint32_t val = 0;
        if (cycle > 64)
        {
          uint32_t thres = std::min<uint32_t>(I2C_SCL_FILTER_THRES_V, cycle >> 4);
          val = I2C_SCL_FILTER_EN | I2C_SDA_FILTER_EN
              | (thres << I2C_SCL_FILTER_THRES_S) | (thres << I2C_SDA_FILTER_THRES_S);
        }
        dev->filter_cfg.val = val;
        uint32_t scl_high_offset = ( val ? 8 : 7 );
#if LGFX_I2C_HAS_CLK_CONF
        dev->clk_conf.sclk_sel = 0; // XTAL
#endif
#else
        dev->scl_filter_cfg.en = cycle > 64;
        dev->scl_filter_cfg.thres = 0;
        dev->sda_filter_cfg.en = cycle > 64;
        dev->sda_filter_cfg.thres = 0;
  /// ESP32 TRM page 286  Table 57: SCL Frequency Configuration
        uint32_t scl_high_offset = ( dev->scl_filter_cfg.en
                                        ? ( dev->scl_filter_cfg.thres <= 2
                                          ? 8 : (6 + dev->scl_filter_cfg.thres)
                                          )
                                        : 7
                                        );

#endif

        uint32_t period_total = cycle - scl_high_offset - 1;
        uint32_t scl_high_period = std::max<uint32_t>(18, (period_total + 1) >> 1);
        uint32_t scl_low_period  = period_total - scl_high_period;
        if (freq > 400000)
        {
          cycle = cycle * freq / 400000;
        }
        uint32_t setup_hold = std::min<uint32_t>(cycle, I2C_SCL_START_HOLD_TIME_V);
        uint32_t stop_hold  = std::min<uint32_t>(setup_hold << 1, I2C_SCL_STOP_HOLD_TIME_V);

#if LGFX_I2C_REG_LAYOUT == 3
        auto wait_high = scl_high_period >> 2;
        dev->scl_high_period.scl_high_period = scl_high_period - wait_high;
        dev->scl_high_period.scl_wait_high_period = wait_high;
        dev->scl_low_period .scl_low_period  = scl_low_period ;
        dev->sda_hold.sda_hold_time     = std::min<uint32_t>(1023u, (scl_high_period >> 4)+1);
        dev->sda_sample.sda_sample_time = std::min<uint32_t>(1023u, (scl_low_period  >> 1));
        dev->scl_stop_hold.scl_stop_hold_time = stop_hold;     //the clock num after the STOP bit's posedge
        dev->scl_stop_setup.scl_stop_setup_time = setup_hold;    //the clock num between the posedge of SCL and the posedge of SDA
        dev->scl_start_hold.scl_start_hold_time = setup_hold;    //the clock num between the negedge of SDA and negedge of SCL for start mark
        dev->scl_rstart_setup.scl_rstart_setup_time = setup_hold;  //the clock num between the posedge of SCL and the negedge of SDA for restart mark
#else

#if defined ( I2C_SCL_WAIT_HIGH_PERIOD )
        auto wait_high = std::min<uint32_t>(scl_high_period - (1 + (scl_high_period >> 3)), I2C_SCL_WAIT_HIGH_PERIOD_V);
        dev->scl_high_period.period = scl_high_period - wait_high;
        dev->scl_high_period.scl_wait_high_period = wait_high;
#else
        dev->scl_high_period.period = scl_high_period;
#endif
        dev->scl_low_period .period = scl_low_period ;

        dev->sda_hold.time   = std::min<uint32_t>(1023u, (scl_high_period >> 1));
        dev->sda_sample.time = std::min<uint32_t>(1023u, (scl_low_period  >> 1));
        dev->scl_stop_hold.time = stop_hold;     //the clock num after the STOP bit's posedge
        dev->scl_stop_setup.time = setup_hold;    //the clock num between the posedge of SCL and the posedge of SDA
        dev->scl_start_hold.time = setup_hold;    //the clock num between the negedge of SDA and negedge of SCL for start mark
        dev->scl_rstart_setup.time = setup_hold;  //the clock num between the posedge of SCL and the negedge of SDA for restart mark
#endif
      }

      updateDev(dev);
      dev->int_clr.val = 0x1FFFF;
      dev->ctr.trans_start = 1;
      i2c_context[i2c_port].state = read ? i2c_context_t::state_t::state_read : i2c_context_t::state_t::state_write;
      i2c_context[i2c_port].last_read_acked = false;
      i2c_context[i2c_port].wait_ack_stage = 1;
      return res;
    }

    // Do not call endTransaction after a failed beginTransaction.
    // Only the task whose beginTransaction succeeded may end that transaction.
    cpp::result<void, error_t> beginTransaction(int i2c_port, int i2c_addr, uint32_t freq, bool read)
    {
      if (isSoftPort(i2c_port)) { return soft_i2c_beginTransaction(i2c_port, i2c_addr, freq, read); }
      if (i2c_port >= LGFX_I2C_PORT_NUM) return cpp::fail(error_t::invalid_arg);
      // Reject invalid addresses before taking the lock or saving shared bus registers.
      if (i2c_addr < I2C_7BIT_ADDR_MIN || i2c_addr > I2C_10BIT_ADDR_MAX) return cpp::fail(error_t::invalid_arg);
      if ((uint32_t)i2c_context[i2c_port].pin_sda >= GPIO_NUM_MAX || (uint32_t)i2c_context[i2c_port].pin_scl >= GPIO_NUM_MAX) return cpp::fail(error_t::invalid_arg);

//ESP_LOGI("LGFX", "i2c::beginTransaction : port:%d / addr:%02x / freq:%d / rw:%d", i2c_port, i2c_addr, freq, read);

      auto dev = getDev(i2c_port);
      i2c_context[i2c_port].lock();
      // Recursive locking supports RMW, not nested transactions. Error cleanup can
      // leave state set to an error, so use the active owner rather than state.
      if (i2c_context[i2c_port].owner.load() == xTaskGetCurrentTaskHandle())
      {
        i2c_context[i2c_port].unlock();
        return cpp::fail(error_t::mode_mismatch);
      }
      i2c_context[i2c_port].owner.store(xTaskGetCurrentTaskHandle());

      if (getBusBusy(dev))
      {
        //ESP_LOGI("LGFX", "i2c::begin wait");
        auto ms = micros();
        do
        {
          taskYIELD();
        }
        while (getBusBusy(dev) && micros() - ms < 128);
      }
      i2c_context[i2c_port].save_reg(dev);

      // Still busy although no transfer of ours is running: a slave glitch can leave the
      // controller waiting for a STOP forever (ESP32 has no FSM reset bit). Recover the bus
      // and the controller as the ESP-IDF driver does before it starts a command (the C2 and
      // C3 skip the peripheral reset there and rely on fsm_rst below).
      if (getBusBusy(dev))
      {
        ESP_LOGV("LGFX", "i2c::beginTransaction : bus busy, recover");
        i2c_stop(i2c_port);
      }

      // A low power port reaches its pads through the low power IO domain, which set_pin()
      // knows nothing about: routing them through the normal GPIO matrix here would
      // disconnect the port from its own pins on every transaction. A shared port keeps
      // the pin setup of the driver that owns it. ( see foreign_bus )
      if (!i2c_context[i2c_port].foreign_bus
#if LGFX_LP_I2C_NUM > 0
       && !isLpPort(i2c_port)
#endif
      )
      {
        set_pin((i2c_port_t)i2c_port, i2c_context[i2c_port].pin_sda, i2c_context[i2c_port].pin_scl);
      }

// ESP-IDF 6 moved this capability from soc_caps.h to hal/i2c_ll.h.
// ESP-IDF leaves out the S2, S3, C2 and C3, as their bit resets only the state
// machine. The C2 and C3 need it anyway: i2c_stop() skips the peripheral reset there.
#if SOC_I2C_SUPPORT_HW_FSM_RST || I2C_LL_SUPPORT_HW_FSM_RST \
 || defined ( CONFIG_IDF_TARGET_ESP32C2 ) || defined ( CONFIG_IDF_TARGET_ESP32C3 )
      dev->ctr.fsm_rst = 1;
#endif

// SCL-low (clock stretch) watchdog. 2^21 source clocks stays past
// i2c_stall_limit_us on every supported source; the ESP32 register below is at
// its ceiling, about 13ms.
#if LGFX_I2C_REG_LAYOUT == 2
      dev->timeout.time_out_value = 21;
      dev->timeout.time_out_en = 1;
#elif LGFX_I2C_REG_LAYOUT == 3
      dev->to.time_out_value = 21;
      dev->to.time_out_en = 1;
#else
      dev->timeout.tout = 0xFFFFF; // max 13ms
#endif
      dev->int_ena.val = 0;
// ---------- i2c_ll_master_init
      typeof(dev->ctr) ctrl_reg;
      ctrl_reg.val = 0;
      ctrl_reg.ms_mode = 1;       // master mode
      ctrl_reg.clk_en = 1;
#if LGFX_LP_I2C_NUM > 0
      // The low power controller reaches the bus only through its internal open drain
      // mode ( sda_force_out = 0 ): with the outputs forced, the state machine runs to
      // completion without ever driving the lines, so no device can respond.
      if (!isLpPort(i2c_port))
#endif
      {
        ctrl_reg.sda_force_out = 1;
        ctrl_reg.scl_force_out = 1;
      }
      dev->ctr.val = ctrl_reg.val;
// ---------- i2c_ll_master_init
      typeof(dev->fifo_conf) fifo_conf_reg;
      fifo_conf_reg.val = 0;
      fifo_conf_reg.tx_fifo_rst = 1;
      fifo_conf_reg.rx_fifo_rst = 1;
      dev->fifo_conf.val = fifo_conf_reg.val;

      fifo_conf_reg.val = 0;
#if defined (CONFIG_IDF_TARGET_ESP32S2) || defined (CONFIG_IDF_TARGET_ESP32C2) || defined (CONFIG_IDF_TARGET_ESP32C3) || defined (CONFIG_IDF_TARGET_ESP32S3) || defined (CONFIG_IDF_TARGET_ESP32P4)
      fifo_conf_reg.fifo_prt_en = 1;
#endif
      dev->fifo_conf.val = fifo_conf_reg.val;

      i2c_context[i2c_port].state = i2c_context_t::state_t::state_disconnect;
      i2c_context[i2c_port].wait_ack_stage = 0;

      return restart(i2c_port, i2c_addr, freq, read);
    }

    cpp::result<void, error_t> endTransaction(int i2c_port)
    {
      if (isSoftPort(i2c_port)) { return soft_i2c_endTransaction(i2c_port); }
      if (i2c_port >= LGFX_I2C_PORT_NUM) return cpp::fail(error_t::invalid_arg);
      // A failed begin or a different task must not stop another owner's transfer.
      if (i2c_context[i2c_port].owner.load() != xTaskGetCurrentTaskHandle())
      { return cpp::fail(error_t::mode_mismatch); }
      return i2c_wait(i2c_port, true);
    }
//*/
    bool busy(int i2c_port)
    {
      if (isSoftPort(i2c_port)) { return false; } // a software port transfers synchronously
      if (i2c_port >= LGFX_I2C_PORT_NUM) { return false; }
      return getBusBusy(getDev(i2c_port));
    }

    void wait(int i2c_port)
    {
      if (isSoftPort(i2c_port)) { return; } // a software port transfers synchronously
      if (i2c_port >= LGFX_I2C_PORT_NUM) { return; }
      auto dev = getDev(i2c_port);
      while (getBusBusy(dev)) { taskYIELD(); }
    }

    cpp::result<void, error_t> writeBytes(int i2c_port, const uint8_t *data, size_t length)
    {
      if (isSoftPort(i2c_port)) { return soft_i2c_writeBytes(i2c_port, data, length); }
      if (i2c_port >= LGFX_I2C_PORT_NUM) { return cpp::fail(error_t::invalid_arg); }
      if (i2c_context[i2c_port].owner.load() != xTaskGetCurrentTaskHandle())
      { return cpp::fail(error_t::mode_mismatch); }
      if (i2c_context[i2c_port].state.has_error()) { return cpp::fail(i2c_context[i2c_port].state.error()); }
      if (i2c_context[i2c_port].state != i2c_context_t::state_write) { return cpp::fail(error_t::mode_mismatch); }
      cpp::result<void, error_t> res {};
      if (!length) return res;

      const uint32_t txfifo_limit = getFifoLen(i2c_port);
      auto dev = getDev(i2c_port);
      auto fifo_addr = getFifoAddr(i2c_port);
      size_t len = ((length - 1) % txfifo_limit) + 1;
      do
      {
        res = i2c_wait(i2c_port);
        if (res.has_error())
        {
          ESP_LOGV("LGFX", "i2c write error : ack wait");
          break;
        }
        i2c_set_cmd(dev, 0, i2c_cmd_write, len, false, i2c_context[i2c_port].check_ack);
        i2c_set_cmd(dev, 1, i2c_cmd_end, 0);
        size_t idx = 0;
        do
        {
          *fifo_addr = data[idx];
        } while (++idx != len);
        updateDev(dev);
        dev->int_clr.val = 0x1FFFF;
        dev->ctr.trans_start = 1;
        i2c_context[i2c_port].wait_ack_stage = 2;
        data += len;
        length -= len;
        len = txfifo_limit;
      } while (length);
      return res;
    }

    cpp::result<void, error_t> readBytes(int i2c_port, uint8_t *readdata, size_t length, bool last_nack)
    {
      if (isSoftPort(i2c_port)) { return soft_i2c_readBytes(i2c_port, readdata, length, last_nack); }
      if (i2c_port >= LGFX_I2C_PORT_NUM) { return cpp::fail(error_t::invalid_arg); }
      if (i2c_context[i2c_port].owner.load() != xTaskGetCurrentTaskHandle())
      { return cpp::fail(error_t::mode_mismatch); }
      if (i2c_context[i2c_port].state.has_error()) { return cpp::fail(i2c_context[i2c_port].state.error()); }
      if (i2c_context[i2c_port].state != i2c_context_t::state_read) { return cpp::fail(error_t::mode_mismatch); }
      cpp::result<void, error_t> res {};
      if (!length) return res;
      // Set again only when this read succeeds, so a failed read leaves no stale value behind.
      i2c_context[i2c_port].last_read_acked = false;

      static constexpr uint32_t intmask = I2C_ACK_ERR_INT_RAW_M | I2C_TIME_OUT_INT_RAW_M | I2C_END_DETECT_INT_RAW_M | I2C_ARBITRATION_LOST_INT_RAW_M;
      const uint32_t rxfifo_limit = getFifoLen(i2c_port);
      auto fifo_addr = getFifoAddr(i2c_port);
      auto dev = getDev(i2c_port);

      size_t len = 0;
#if LGFX_I2C_REG_LAYOUT == 3
      uint32_t us_limit = ((dev->scl_high_period.scl_high_period + dev->scl_high_period.scl_wait_high_period + dev->scl_low_period.scl_low_period) << 1);
#elif LGFX_I2C_REG_LAYOUT == 2
      uint32_t us_limit = ((dev->scl_high_period.period + dev->scl_low_period.period) << 1);
#else
      uint32_t us_limit = (dev->scl_high_period.period + dev->scl_low_period.period);
#endif
      do
      {
        res = i2c_wait(i2c_port);
        if (res.has_error())
        {
          ESP_LOGV("LGFX", "i2c read error : ack wait");
          break;
        }

        len = length < rxfifo_limit ? length : rxfifo_limit;
#if defined ( CONFIG_IDF_TARGET_ESP32 ) || !defined ( CONFIG_IDF_TARGET )
        // workaround for ESP32 i2c bug.
        if (last_nack && len == length && len > 1) { len -= 1; }
#endif
        length -= len;
        i2c_set_cmd(dev, 1, i2c_cmd_end, 0, false);
        bool flg_nack = (last_nack && length == 0);
        i2c_set_cmd(dev, 0, i2c_cmd_read, len - (flg_nack ? 1 : 0), false);
        if (flg_nack) {
          i2c_set_cmd(dev, (len == 1) ? 0 : 1, i2c_cmd_read, 1, true);
          i2c_set_cmd(dev, 2, i2c_cmd_end, 0, false);
        }
        updateDev(dev);
        dev->int_clr.val = intmask;
        dev->ctr.trans_start = 1;
        i2c_context[i2c_port].wait_ack_stage = 2;

        uint32_t us = lgfx::micros();
        taskYIELD();
        int delayus = ((us_limit + 2) >> 2) - (lgfx::micros() - us);
        if (delayus > 0) {
          delayMicroseconds(delayus);
        }
        do
        {
          us = lgfx::micros();
          do
          {
            taskYIELD();
          } while ((len>>1) >= getRxFifoCount(dev) && !(dev->int_raw.val & intmask) && ((lgfx::micros() - us) <= us_limit + i2c_stall_limit_us));

          if (0 == getRxFifoCount(dev))
          {
            uint32_t int_raw_val = dev->int_raw.val;
            i2c_stop(i2c_port);
            if ((int_raw_val & I2C_ACK_ERR_INT_RAW_M)
             && !(int_raw_val & (I2C_TIME_OUT_INT_RAW_M | I2C_ARBITRATION_LOST_INT_RAW_M)))
            { // Pure address NACK means no device is present: not a timeout, so no warning.
              ESP_LOGV("LGFX", "i2c read error : nack");
            }
            else
            {
              ESP_LOGW("LGFX", "i2c read error : read timeout");
            }
            res = cpp::fail(error_t::connection_lost);
            i2c_context[i2c_port].state = cpp::fail(error_t::connection_lost);
            i2c_context[i2c_port].wait_ack_stage = 0;
            return res;
          }
          *readdata++ = *fifo_addr;
        } while (--len);
      } while (length);

      if (res.has_value()) { i2c_context[i2c_port].last_read_acked = !last_nack; }
      return res;
    }

    cpp::result<void, error_t> transactionWrite(int i2c_port, int addr, const uint8_t *writedata, uint8_t writelen, uint32_t freq)
    {
      auto res = beginTransaction(i2c_port, addr, freq, false);
      if (res.has_error()) { return res; } // No transaction was acquired.
      res = writeBytes(i2c_port, writedata, writelen);
      auto last = endTransaction(i2c_port);
      return res.has_error() ? res : last;
    }

    cpp::result<void, error_t> transactionWriteIgnoreAck(int i2c_port, int addr, const uint8_t *writedata, uint8_t writelen, uint32_t freq)
    {
      if (i2c_port < 0 || i2c_port >= LGFX_HP_I2C_NUM) { return cpp::fail(error_t::invalid_arg); }
      auto& ctx = i2c_context[i2c_port];
      // Hold an outer recursive lock until the ACK policy is restored, even if
      // error cleanup releases the transaction's own lock before returning.
      ctx.lock();
      if (ctx.owner.load() == xTaskGetCurrentTaskHandle())
      {
        ctx.unlock();
        return cpp::fail(error_t::mode_mismatch);
      }
      ctx.check_ack = false;
      auto res = transactionWrite(i2c_port, addr, writedata, writelen, freq);
      ctx.check_ack = true;
      ctx.unlock();
      return res;
    }

    cpp::result<void, error_t> transactionRead(int i2c_port, int addr, uint8_t *readdata, uint8_t readlen, uint32_t freq)
    {
      auto res = beginTransaction(i2c_port, addr, freq, true);
      if (res.has_error()) { return res; } // No transaction was acquired.
      res = readBytes(i2c_port, readdata, readlen, true);
      auto last = endTransaction(i2c_port);
      return res.has_error() ? res : last;
    }

    cpp::result<void, error_t> transactionWriteRead(int i2c_port, int addr, const uint8_t *writedata, uint8_t writelen, uint8_t *readdata, size_t readlen, uint32_t freq)
    {
      auto res = beginTransaction(i2c_port, addr, freq, false);
      if (res.has_error()) { return res; } // No transaction was acquired.
      if ((res = writeBytes(i2c_port, writedata, writelen)).has_value()
       && (res = restart(i2c_port, addr, freq, true)).has_value()
      )
      {
        res = readBytes(i2c_port, readdata, readlen, true);
      }
      auto last = endTransaction(i2c_port);
      return res.has_error() ? res : last;
    }

    cpp::result<uint8_t, error_t> readRegister8(int i2c_port, int addr, uint8_t reg, uint32_t freq)
    {
      auto res = transactionWriteRead(i2c_port, addr, &reg, 1, &reg, 1, freq);
      if (res.has_value()) { return reg; }
      return cpp::fail( res.error() );
    }

    cpp::result<void, error_t> writeRegister8(int i2c_port, int addr, uint8_t reg, uint8_t data, uint8_t mask, uint32_t freq)
    {
      uint8_t tmp[2] = { reg, data };
      if (!mask) { return transactionWrite(i2c_port, addr, tmp, 2, freq); }

      // Soft ports are not covered by the atomic hardware read/modify/write.
      if (isSoftPort(i2c_port))
      {
        auto res = transactionWriteRead(i2c_port, addr, &reg, 1, &tmp[1], 1, freq);
        if (res.has_error()) { return res; }
        tmp[1] = (tmp[1] & mask) | data;
        return transactionWrite(i2c_port, addr, tmp, 2, freq);
      }

      // Keep the read/modify/write atomic while retaining the STOP between transfers.
      // Each transfer takes the recursive mutex again and releases only its own level.
      // This serializes lgfx callers only; other drivers on a shared bus can transfer
      // between the STOP and the next START.
      if (i2c_port >= LGFX_I2C_PORT_NUM) { return cpp::fail(error_t::invalid_arg); }
      i2c_context[i2c_port].lock();
      SemaphoreHandle_t mutex = i2c_context[i2c_port].mtx;
      struct lock_guard_t
      {
        SemaphoreHandle_t mutex;
        ~lock_guard_t() { xSemaphoreGiveRecursive(mutex); }
      } guard { mutex };

      auto res = transactionWriteRead(i2c_port, addr, &reg, 1, &tmp[1], 1, freq);
      if (res.has_error()) { return res; }
      tmp[1] = (tmp[1] & mask) | data;
      return transactionWrite(i2c_port, addr, tmp, 2, freq);
    }




    enum pin_index_t {
      SEARCH_SCL_IDX,
      SEARCH_SDA_IDX,
      PIN_SCL_IDX,
      PIN_SDA_IDX,
    };

    i2c_temporary_switcher_t::i2c_temporary_switcher_t(int i2c_port, int pin_sda, int pin_scl)
    : _i2c_port { i2c_port }
    {
#if defined ( I2C0_SDA_PAD_IN_IDX )
 #define I2CEXT0_SDA_IN_IDX I2C0_SDA_PAD_IN_IDX
 #define I2CEXT0_SCL_IN_IDX I2C0_SCL_PAD_IN_IDX
 #if defined ( I2C1_SDA_PAD_IN_IDX )
  #define I2CEXT1_SDA_IN_IDX I2C1_SDA_PAD_IN_IDX
  #define I2CEXT1_SCL_IN_IDX I2C1_SCL_PAD_IN_IDX
 #endif
#endif

      int peri_sig_sda = I2CEXT0_SDA_IN_IDX;
      int peri_sig_scl = I2CEXT0_SCL_IN_IDX;
#if defined (I2CEXT1_SDA_IN_IDX)
      if (i2c_port != 0) {
        peri_sig_sda = I2CEXT1_SDA_IN_IDX;
        peri_sig_scl = I2CEXT1_SCL_IN_IDX;
      }
#endif
      int search_sda = search_pin_number(peri_sig_sda);
      int search_scl = search_pin_number(peri_sig_scl);

      if (search_sda != pin_sda || search_scl != pin_scl) {
        _backuped = true;
        if (pin_sda >= 0 || pin_scl >= 0) {
          _pin_backup[PIN_SDA_IDX].setPin(pin_sda);
          _pin_backup[PIN_SDA_IDX].backup();
          _pin_backup[PIN_SCL_IDX].setPin(pin_scl);
          _pin_backup[PIN_SCL_IDX].backup();
        }
        if (search_sda >= 0 || search_scl >= 0) {
#if defined ( ARDUINO ) && __has_include (<Wire.h>)
          _twowire = nullptr;
          if (search_sda >=0 && search_scl >= 0) {
#if defined ( LGFX_TWOWIRE_HAS_END )
            _twowire = &Wire;
#if defined (I2CEXT1_SDA_IN_IDX)
            if (i2c_port != 0) { _twowire = &Wire1; }
#endif
            _twowire->end();
#endif
          }
#endif
          i2c::release(_i2c_port);
          _pin_backup[SEARCH_SDA_IDX].setPin(search_sda);
          _pin_backup[SEARCH_SCL_IDX].setPin(search_scl);
          _pin_backup[SEARCH_SDA_IDX].backup();
          _pin_backup[SEARCH_SCL_IDX].backup();
          _need_reinit = true;
        }
        i2c::init(_i2c_port, pin_sda, pin_scl);
      }
    }

    void i2c_temporary_switcher_t::restore(void) {
      if (_backuped) {
        i2c::release(_i2c_port);
        for (auto &b : _pin_backup) {
          b.restore();
        }
        // if (sda >= 0 && scl >= 0) {
        if (_need_reinit) {
          int sda = _pin_backup[SEARCH_SDA_IDX].getPin();
          int scl = _pin_backup[SEARCH_SCL_IDX].getPin();
#if defined ( ARDUINO ) && __has_include (<Wire.h>)
          if (_twowire) {
            _twowire->begin(sda, scl);
          }
#endif
          i2c::init(_i2c_port, sda, scl);
        }
      }
    }

  }

//----------------------------------------------------------------------------
 }
}

#endif
