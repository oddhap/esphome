#include "st7789v.h"
#include "esphome/core/log.h"
#include "esphome/core/macros.h"
#include "esphome/core/version.h"

#include <algorithm>
#include <cstring>

namespace esphome {
namespace st7789v {

static const char *const TAG = "st7789v";
static const size_t TEMP_BUFFER_SIZE = 128;

void ST7789V::setup() {
  ESP_LOGCONFIG(TAG, "Setting up SPI ST7789V...");
#ifdef USE_POWER_SUPPLY
  this->power_.request();
  // the PowerSupply component takes care of post turn-on delay
#endif

#ifdef USE_ESP8266
  if (this->get_buffer_length_() > (0.8*ESP.getFreeHeap()) ) {
    ESP_LOGD(TAG,"Not enough Heap RAM, force no frame buffer mode, increase SPI rate");
    set_no_disp_buffer(true);
    this->set_data_rate(spi::DATA_RATE_40MHZ);
  }  
#endif

  this->spi_setup();
  this->dc_pin_->setup();  // OUTPUT

  this->init_reset_();

  this->write_command_(ST7789_SLPOUT);  // Sleep out
  delay(120);                           // NOLINT

  this->write_command_(ST7789_NORON);  // Normal display mode on

  // *** display and color format setting ***
  this->write_command_(ST7789_MADCTL);
  this->write_data_(ST7789_MADCTL_COLOR_ORDER);

  // JLX240 display datasheet
  this->write_command_(0xB6);
  this->write_data_(0x0A);
  this->write_data_(0x82);

  this->write_command_(ST7789_COLMOD);
  this->write_data_(0x55);
  delay(10);

  // *** ST7789V Frame rate setting ***
  this->write_command_(ST7789_PORCTRL);
  this->write_data_(0x0c);
  this->write_data_(0x0c);
  this->write_data_(0x00);
  this->write_data_(0x33);
  this->write_data_(0x33);

  this->write_command_(ST7789_GCTRL);  // Voltages: VGH / VGL
  this->write_data_(0x35);

  // *** ST7789V Power setting ***
  this->write_command_(ST7789_VCOMS);
  this->write_data_(0x28);  // JLX240 display datasheet

  this->write_command_(ST7789_LCMCTRL);
  this->write_data_(0x0C);

  this->write_command_(ST7789_VDVVRHEN);
  this->write_data_(0x01);
  this->write_data_(0xFF);

  this->write_command_(ST7789_VRHS);  // voltage VRHS
  this->write_data_(0x10);

  this->write_command_(ST7789_VDVS);
  this->write_data_(0x20);

  this->write_command_(ST7789_FRCTRL2);
  this->write_data_(0x0f);

  this->write_command_(ST7789_PWCTRL1);
  this->write_data_(0xa4);
  this->write_data_(0xa1);

  // *** ST7789V gamma setting ***
  this->write_command_(ST7789_PVGAMCTRL);
  this->write_data_(0xd0);
  this->write_data_(0x00);
  this->write_data_(0x02);
  this->write_data_(0x07);
  this->write_data_(0x0a);
  this->write_data_(0x28);
  this->write_data_(0x32);
  this->write_data_(0x44);
  this->write_data_(0x42);
  this->write_data_(0x06);
  this->write_data_(0x0e);
  this->write_data_(0x12);
  this->write_data_(0x14);
  this->write_data_(0x17);

  this->write_command_(ST7789_NVGAMCTRL);
  this->write_data_(0xd0);
  this->write_data_(0x00);
  this->write_data_(0x02);
  this->write_data_(0x07);
  this->write_data_(0x0a);
  this->write_data_(0x28);
  this->write_data_(0x31);
  this->write_data_(0x54);
  this->write_data_(0x47);
  this->write_data_(0x0e);
  this->write_data_(0x1c);
  this->write_data_(0x17);
  this->write_data_(0x1b);
  this->write_data_(0x1e);

  this->write_command_(ST7789_INVON);

  this->write_gamma_curve_();

  // Clear display - ensures we do not see garbage at power-on
  this->draw_filled_rect_(0, 0, this->get_width_internal() - 1, this->get_height_internal() - 1, 0x0000);

  delay(120);  // NOLINT

  this->write_command_(ST7789_DISPON);  // Display on
  delay(120);                           // NOLINT

  backlight_(true);
  this->initialized_ = true;



 if (this->no_disp_buffer_ ) {
    ESP_LOGD(TAG,"Skipping display buffer allocation");
  } else {
    ESP_LOGD(TAG,"Init display buffer allocation");
    this->init_internal_(this->get_buffer_length_());
    if (this->buffer_ == nullptr) {
      ESP_LOGE(TAG, "Could not allocate display buffer, consider no_disp_buffer");
      this->mark_failed();
      return;
    }
    memset(this->buffer_, 0x00, this->get_buffer_length_());
  }
}

void ST7789V::dump_config() {
  LOG_DISPLAY("", "SPI ST7789V", this);
  ESP_LOGCONFIG(TAG, "  Model: %s", this->model_str_);
  ESP_LOGCONFIG(TAG, "  Height: %u", this->height_);
  ESP_LOGCONFIG(TAG, "  Width: %u", this->width_);
  ESP_LOGCONFIG(TAG, "  Height Offset: %u", this->offset_height_);
  ESP_LOGCONFIG(TAG, "  Width Offset: %u", this->offset_width_);
  ESP_LOGCONFIG(TAG, "  8-bit color mode: %s", YESNO(this->eightbitcolor_));
  ESP_LOGCONFIG(TAG, "  No Display buffer mode: %s", YESNO(this->no_disp_buffer_));
  LOG_PIN("  CS Pin: ", this->cs_);
  LOG_PIN("  DC Pin: ", this->dc_pin_);
  LOG_PIN("  Reset Pin: ", this->reset_pin_);
  LOG_PIN("  B/L Pin: ", this->backlight_pin_);
  LOG_UPDATE_INTERVAL(this);
  ESP_LOGCONFIG(TAG, "  Data rate: %dMHz", (unsigned) (this->data_rate_ / 1000000));
#ifdef USE_POWER_SUPPLY
  ESP_LOGCONFIG(TAG, "  Power Supply Configured: yes");
#endif
}

float ST7789V::get_setup_priority() const { return setup_priority::PROCESSOR; }


void ST7789V::update() {
  if (this->is_failed())
    return;
  if (this->no_disp_buffer_) {
    if (this->writer_local_.has_value())
      (*this->writer_local_)(*this);
  } else {
    this->clear();
    if (this->writer_local_.has_value())
      (*this->writer_local_)(*this);
    this->write_display_data();
  }
}





void ST7789V::set_gamma_curve(uint8_t curve) {
  if (curve < 1 || curve > 4)
    return;
  this->gamma_curve_ = curve;
  if (this->initialized_)  // otherwise setup() sends it
    this->write_gamma_curve_();
}

void ST7789V::write_gamma_curve_() {
  if (this->gamma_curve_ == 0)
    return;
  this->write_command_(ST7789_GAMSET);
  this->write_data_(1 << (this->gamma_curve_ - 1));
}

void ST7789V::set_model_str(const char *model_str) { this->model_str_ = model_str; }

void ST7789V::write_display_data() {
  uint16_t x1 = this->offset_width_;
  uint16_t x2 = x1 + get_width_internal() - 1;
  uint16_t y1 = this->offset_height_;
  uint16_t y2 = y1 + get_height_internal() - 1;

  if (this->no_disp_buffer_ ) {
    return;
  } 
  this->enable();

  // set column(x) address
  this->dc_pin_->digital_write(false);
  this->write_byte(ST7789_CASET);
  this->dc_pin_->digital_write(true);
  this->write_addr_(x1, x2);
  // set page(y) address
  this->dc_pin_->digital_write(false);
  this->write_byte(ST7789_RASET);
  this->dc_pin_->digital_write(true);
  this->write_addr_(y1, y2);
  // write display memory
  this->dc_pin_->digital_write(false);
  this->write_byte(ST7789_RAMWR);
  this->dc_pin_->digital_write(true);

  if (this->eightbitcolor_) {
    uint8_t temp_buffer[TEMP_BUFFER_SIZE];
    size_t temp_index = 0;
    for (int line = 0; line < (int) this->get_buffer_length_(); line = line + this->get_width_internal()) {
      for (int index = 0; index < this->get_width_internal(); ++index) {
#if ESPHOME_VERSION_CODE >= VERSION_CODE(2026, 11, 0)
        auto color = display::ColorUtil::color_to_565(display::ColorUtil::to_color(
            this->buffer_[index + line], display::ColorBitness::COLOR_BITNESS_332, true));
#else
        auto color = display::ColorUtil::color_to_565(
            display::ColorUtil::to_color(this->buffer_[index + line], display::ColorOrder::COLOR_ORDER_RGB,
                                         display::ColorBitness::COLOR_BITNESS_332, true));
#endif
        temp_buffer[temp_index++] = (uint8_t) (color >> 8);
        temp_buffer[temp_index++] = (uint8_t) color;
        if (temp_index == TEMP_BUFFER_SIZE) {
          this->write_array(temp_buffer, TEMP_BUFFER_SIZE);
          temp_index = 0;
        }
      }
    }
    if (temp_index != 0)
      this->write_array(temp_buffer, temp_index);
  } else {
    this->write_array(this->buffer_, this->get_buffer_length_());
  }

  this->disable();
}

void ST7789V::init_reset_() {
  if (this->reset_pin_ != nullptr) {
    this->reset_pin_->setup();
    this->reset_pin_->digital_write(true);
    delay(1);
    // Trigger Reset
    this->reset_pin_->digital_write(false);
    delay(1);
    // Wake up
    this->reset_pin_->digital_write(true);
    delay(5);
  }
}

void ST7789V::backlight_(bool onoff) {
  if (this->backlight_pin_ != nullptr) {
    this->backlight_pin_->setup();
    this->backlight_pin_->digital_write(onoff);
  }
}

void ST7789V::write_command_(uint8_t value) {
  this->enable();
  this->dc_pin_->digital_write(false);
  this->write_byte(value);
  this->dc_pin_->digital_write(true);
  this->disable();
}

void ST7789V::write_data_(uint8_t value) {
  this->dc_pin_->digital_write(true);
  this->enable();
  this->write_byte(value);
  this->disable();
}

void ST7789V::write_addr_(uint16_t addr1, uint16_t addr2) {
  static uint8_t byte[4];
  byte[0] = (addr1 >> 8) & 0xFF;
  byte[1] = addr1 & 0xFF;
  byte[2] = (addr2 >> 8) & 0xFF;
  byte[3] = addr2 & 0xFF;

  this->dc_pin_->digital_write(true);
  this->write_array(byte, 4);
}

void ST7789V::write_color_(uint16_t color, uint32_t size) {
  uint8_t chunk[TEMP_BUFFER_SIZE];
  const uint32_t chunk_pixels = TEMP_BUFFER_SIZE / 2;
  const uint32_t fill = std::min(size, chunk_pixels);
  for (uint32_t i = 0; i < fill; i++) {
    chunk[i * 2] = (color >> 8) & 0xFF;
    chunk[i * 2 + 1] = color & 0xFF;
  }

  this->dc_pin_->digital_write(true);
  while (size > 0) {
    const uint32_t batch = std::min(size, chunk_pixels);
    this->write_array(chunk, batch * 2);
    size -= batch;
  }
}

size_t ST7789V::get_buffer_length_() {
  if (this->eightbitcolor_) {
    return size_t(this->get_width_internal()) * size_t(this->get_height_internal());
  }
  return size_t(this->get_width_internal()) * size_t(this->get_height_internal()) * 2;
}

// Draw a filled rectangle
// x1: Start X coordinate
// y1: Start Y coordinate
// x2: End X coordinate
// y2: End Y coordinate
// color: color
void ST7789V::draw_filled_rect_(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color) {
  this->enable();
  this->dc_pin_->digital_write(false);
  this->write_byte(ST7789_CASET);  // set column(x) address
  this->dc_pin_->digital_write(true);
  this->write_addr_(x1 + this->offset_width_, x2 + this->offset_width_);

  this->dc_pin_->digital_write(false);
  this->write_byte(ST7789_RASET);  // set Page(y) address
  this->dc_pin_->digital_write(true);
  this->write_addr_(y1 + this->offset_height_, y2 + this->offset_height_);
  this->dc_pin_->digital_write(false);
  this->write_byte(ST7789_RAMWR);  // begin a write to memory
  this->dc_pin_->digital_write(true);
  this->write_color_(color, uint32_t(x2 - x1 + 1) * uint32_t(y2 - y1 + 1));
  this->disable();
}

void ST7789V::fill_rect_fast(int x, int y, int w, int h, Color color) {
  if (w <= 0 || h <= 0)
    return;
  const int x1 = std::max(x, 0);
  const int y1 = std::max(y, 0);
  const int x2 = std::min(x + w, this->get_width_internal()) - 1;
  const int y2 = std::min(y + h, this->get_height_internal()) - 1;
  if (x1 > x2 || y1 > y2)
    return;
  this->draw_filled_rect_(x1, y1, x2, y2, display::ColorUtil::color_to_565(color));
}

void HOT ST7789V::draw_absolute_pixel_internal(int x, int y, Color color) {
  if (x >= this->get_width_internal() || x < 0 || y >= this->get_height_internal() || y < 0)
    return;

  if (this->no_disp_buffer_ ) {
      this->enable();
      this->dc_pin_->digital_write(false);
      this->write_byte(ST7789_CASET);  // set column(x) address
      this->dc_pin_->digital_write(true);
      this->write_addr_(x + this->offset_width_, x + this->offset_width_);
      this->dc_pin_->digital_write(false);
      this->write_byte(ST7789_RASET);  // set Page(y) address
      this->dc_pin_->digital_write(true);
      this->write_addr_(y + this->offset_height_, y + this->offset_height_);
      this->dc_pin_->digital_write(false);
      this->write_byte(ST7789_RAMWR);  // begin a write to memory
      this->dc_pin_->digital_write(true);
      auto color565 = display::ColorUtil::color_to_565(color);
      this->write_byte((color565>>8)&0xff);
      this->write_byte(color565&0xff);
      this->disable();
  } else if (this->buffer_ != nullptr) {
    if (this->eightbitcolor_) {
      auto color332 = display::ColorUtil::color_to_332(color);
      uint32_t pos = (x + y * this->get_width_internal());
      this->buffer_[pos] = color332;
    } else {
      auto color565 = display::ColorUtil::color_to_565(color);
      uint32_t pos = (x + y * this->get_width_internal()) * 2;
      this->buffer_[pos++] = (color565 >> 8) & 0xff;
      this->buffer_[pos] = color565 & 0xff;
    }
  }
}

}  // namespace st7789v
}  // namespace esphome
