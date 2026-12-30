#ifndef SY7696B_HPP
#define SY7696B_HPP

#include <cstdint>
#include <mutex>

#include "esp_err.h"

#include "sy7696b_status.hpp"

// Synchronous task-context access to the SY7696B on a board-owned I2C bus.
// The board supplies VIN and asserts EN before register access. Keep both
// stable throughout an operation. The device resets its registers in SLEEP.
class Sy7696b {
public:
    using Status = Sy7696bStatus::Status;

    Sy7696b() = default;
    Sy7696b(const Sy7696b&) = delete;
    Sy7696b& operator=(const Sy7696b&) = delete;

    // Attach during startup before sharing the object. Registration does not
    // access the bus, so it is safe while the device is unpowered. The board
    // keeps this object and its bus alive for the firmware lifetime.
    using ReadRegister = esp_err_t (*)(void*, std::uint8_t, std::uint8_t*);
    using WriteRegister = esp_err_t (*)(void*, std::uint8_t, std::uint8_t);
    esp_err_t attach(void* context, ReadRegister read, WriteRegister write);
    bool is_attached() const;

    // Read Operation Mode Control and Fault Flag in two transactions. If either
    // read fails, out_status is unchanged.
    esp_err_t read_status(Status& out_status) const;

    // Read-only snapshot of registers 0x00 through 0x08 while VIN is enabled.
    esp_err_t log_registers() const;

    // Request a rail transition through ON/OFF. The power owner waits at least
    // 2.5 ms after EN rises before enabling. An incomplete VCOM write blocks enable.
    esp_err_t set_rails_enabled(bool enabled);

    // Request and wait for a rail transition. Call serially with other rail
    // operations from the power owner. Report any PMIC fault code during startup.
    esp_err_t enable_rails_and_wait(std::uint8_t& out_fault_code);
    esp_err_t disable_rails_and_wait();

    // Program VCOM in standby after the rails have shut down. Accepts -5000 to
    // 0 mV in steps of 10 mV. Retry after a write error to set both registers.
    esp_err_t set_vcom_mv(int voltage_mv);

private:
    // The caller holds register_mutex_ across each complete operation.
    esp_err_t read_register(std::uint8_t address, std::uint8_t& out_value) const;
    esp_err_t write_register(std::uint8_t address, std::uint8_t value);

    void* context_ = nullptr;
    ReadRegister read_ = nullptr;
    WriteRegister write_ = nullptr;
    mutable std::timed_mutex register_mutex_;
    bool is_vcom_update_incomplete_ = false;
};

#endif
