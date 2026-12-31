#include "sy7696b.hpp"

#include <chrono>
#include <mutex>
#include <thread>

#include "esp_log.h"

namespace {

constexpr std::uint8_t kOperationModeRegister = 0x00;
constexpr std::uint8_t kVcomLowRegister = 0x01;
constexpr std::uint8_t kVddhExtRegister = 0x02;
constexpr std::uint8_t kFaultFlagRegister = 0x07;
constexpr std::uint8_t kVcomHighRegisterMask = 0x80;
constexpr std::uint16_t kVcomHighCodeMask = 0x100;
constexpr int kVcomMinMv = -5000;
constexpr int kVcomStepMv = 10;
constexpr std::chrono::milliseconds kRegisterLockTimeout{500};
constexpr std::chrono::milliseconds kPowerGoodTimeout{350};
constexpr std::chrono::milliseconds kPowerGoodPollInterval{10};
// Rev. 1.0 p. 25: default shutdown turns VP off after 20 ms and VN off
// after a further 100 ms. PG drops at the start of that sequence.
constexpr std::chrono::milliseconds kRailShutdownDelay{130};

}  // namespace

esp_err_t Sy7696b::attach(void* context, ReadRegister read, WriteRegister write)
{
    if (!read || !write) return ESP_ERR_INVALID_ARG;
    if (is_attached()) return ESP_ERR_INVALID_STATE;
    context_ = context;
    read_ = read;
    write_ = write;
    return ESP_OK;
}

bool Sy7696b::is_attached() const
{
    return read_ && write_;
}

esp_err_t Sy7696b::read_status(Status& out_status) const
{
    const std::unique_lock lock(register_mutex_, kRegisterLockTimeout);
    if (!lock) {
        return ESP_ERR_TIMEOUT;
    }

    std::uint8_t mode;
    esp_err_t err = read_register(kOperationModeRegister, mode);
    if (err != ESP_OK) {
        return err;
    }

    std::uint8_t fault;
    err = read_register(kFaultFlagRegister, fault);
    if (err != ESP_OK) {
        return err;
    }

    out_status = Sy7696bStatus::decode_status(mode, fault);
    return ESP_OK;
}

esp_err_t Sy7696b::log_registers() const
{
    const std::unique_lock lock(register_mutex_, kRegisterLockTimeout);
    if (!lock) return ESP_ERR_TIMEOUT;

    std::uint8_t registers[9]{};
    for (std::uint8_t reg = 0; reg < sizeof(registers); ++reg) {
        const auto err = read_register(reg, registers[reg]);
        if (err != ESP_OK) return err;
    }
    ESP_LOGI("sy7696b", "Registers 00..08: %02x %02x %02x %02x %02x %02x %02x %02x %02x",
             static_cast<unsigned>(registers[0]), static_cast<unsigned>(registers[1]),
             static_cast<unsigned>(registers[2]), static_cast<unsigned>(registers[3]),
             static_cast<unsigned>(registers[4]), static_cast<unsigned>(registers[5]),
             static_cast<unsigned>(registers[6]), static_cast<unsigned>(registers[7]),
             static_cast<unsigned>(registers[8]));
    return ESP_OK;
}

esp_err_t Sy7696b::set_rails_enabled(bool enabled)
{
    const std::unique_lock lock(register_mutex_, kRegisterLockTimeout);
    if (!lock) {
        return ESP_ERR_TIMEOUT;
    }
    if (enabled && is_vcom_update_incomplete_) {
        return ESP_ERR_INVALID_STATE;
    }

    std::uint8_t mode;
    const esp_err_t err = read_register(kOperationModeRegister, mode);
    if (err != ESP_OK) {
        return err;
    }

    const auto updated = static_cast<std::uint8_t>(
        (mode & ~Sy7696bStatus::kOnOffMask) | (enabled ? Sy7696bStatus::kOnOffMask : 0));
    if (updated == mode) {
        return ESP_OK;
    }
    return write_register(kOperationModeRegister, updated);
}

esp_err_t Sy7696b::enable_rails_and_wait(std::uint8_t& out_fault_code)
{
    out_fault_code = 0;
    const auto snapshot = log_registers();
    if (snapshot != ESP_OK) return snapshot;
    Status standby{};
    esp_err_t err = read_status(standby);
    if (err != ESP_OK) return err;
    ESP_LOGI("sy7696b", "Before ON: fault=0x%02x PG=%d ON=%d",
             static_cast<unsigned>(standby.raw_fault_flag), standby.is_power_good, standby.is_on);
    err = set_rails_enabled(true);
    if (err != ESP_OK) {
        return err;
    }

    const auto deadline = std::chrono::steady_clock::now() + kPowerGoodTimeout;
    do {
        Status status{};
        err = read_status(status);
        if (err != ESP_OK) {
            return err;
        }
        if (status.fault_code != 0) {
            ESP_LOGW("sy7696b", "Fault Flag (0x07)=0x%02x fault_code=0x%02x pg=%d on=%d",
                     static_cast<unsigned>(status.raw_fault_flag),
                     static_cast<unsigned>(status.fault_code), status.is_power_good, status.is_on);
            out_fault_code = status.fault_code;
            return ESP_ERR_INVALID_STATE;
        }
        if (status.is_on && status.is_power_good) {
            return ESP_OK;
        }
        std::this_thread::sleep_for(kPowerGoodPollInterval);
    } while (std::chrono::steady_clock::now() < deadline);
    return ESP_ERR_TIMEOUT;
}

esp_err_t Sy7696b::disable_rails_and_wait()
{
    esp_err_t err = set_rails_enabled(false);
    if (err != ESP_OK) {
        return err;
    }
    std::this_thread::sleep_for(kRailShutdownDelay);

    Status status{};
    err = read_status(status);
    if (err != ESP_OK) {
        return err;
    }
    return status.is_on || status.is_power_good ? ESP_ERR_INVALID_STATE : ESP_OK;
}

esp_err_t Sy7696b::set_vcom_mv(int voltage_mv)
{
    if (voltage_mv < kVcomMinMv || voltage_mv > 0 || voltage_mv % kVcomStepMv != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    const std::unique_lock lock(register_mutex_, kRegisterLockTimeout);
    if (!lock) {
        return ESP_ERR_TIMEOUT;
    }

    std::uint8_t mode;
    esp_err_t err = read_register(kOperationModeRegister, mode);
    if (err != ESP_OK) {
        return err;
    }
    if ((mode & Sy7696bStatus::kOnOffMask) != 0) {
        return ESP_ERR_INVALID_STATE;
    }

    std::uint8_t vddh_ext;
    err = read_register(kVddhExtRegister, vddh_ext);
    if (err != ESP_OK) {
        return err;
    }

    // Rev. 1.0, pp. 15-16. Preserve the delay and reserved bits in 0x02.
    const auto code = static_cast<std::uint16_t>(-voltage_mv / kVcomStepMv);
    const auto updated_vddh_ext = static_cast<std::uint8_t>(
        (vddh_ext & ~kVcomHighRegisterMask) |
        ((code & kVcomHighCodeMask) != 0 ? kVcomHighRegisterMask : 0));

    // An I2C write failure can leave the two registers holding different updates.
    is_vcom_update_incomplete_ = true;
    err = write_register(kVcomLowRegister, static_cast<std::uint8_t>(code));
    if (err != ESP_OK) {
        return err;
    }
    err = write_register(kVddhExtRegister, updated_vddh_ext);
    if (err != ESP_OK) return err;
    std::uint8_t low = 0, high = 0;
    err = read_register(kVcomLowRegister, low);
    if (err != ESP_OK) return err;
    err = read_register(kVddhExtRegister, high);
    if (err != ESP_OK) return err;
    const auto actual = static_cast<std::uint16_t>(low |
        ((high & kVcomHighRegisterMask) != 0 ? kVcomHighCodeMask : 0));
    if (actual != code) return ESP_ERR_INVALID_RESPONSE;
    is_vcom_update_incomplete_ = false;
    ESP_LOGI("sy7696b", "VCOM calibrated %d mV readback=0x%03x standby mode=0x%02x",
             voltage_mv, static_cast<unsigned>(actual), static_cast<unsigned>(mode));
    return ESP_OK;
}

esp_err_t Sy7696b::read_register(std::uint8_t address, std::uint8_t& out_value) const
{
    if (!is_attached()) {
        return ESP_ERR_INVALID_STATE;
    }

    return read_(context_, address, &out_value);
}

esp_err_t Sy7696b::write_register(std::uint8_t address, std::uint8_t value)
{
    if (!is_attached()) return ESP_ERR_INVALID_STATE;
    return write_(context_, address, value);
}
