#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "globals/memory_layout.h"

#include "utils/ExtendedTypes.h"

#include "modules/cache.h"
#include "modules/device.h"

#include "cpu/cpu_instructions.h"
#include "cpu/cpu_addressing_modes.h"
#include "cpu/cpu.h"


#define _CPU_DEBUG_
#undef _CPU_DEBUG_

#define _CPU_DEEP_DEBUG_
#undef _CPU_DEEP_DEBUG_
                


#ifdef _CPU_DEBUG_
#include "utils/Log.h"
#elif defined _CPU_DEEP_DEBUG_
#include "utils/Log.h"
#endif


static int halted = 0;


const char* cpu_state_name[CS_COUNT] = {
    "CS_FETCH_INSTRUCTION", 
    "CS_FETCH_ADDRESSING_MODES", 
    "CS_FETCH_ARGUMENT_BYTES", 
    "CS_COMPUTE_ADDRESS",    // computes the absolute address from the addressing mode and arguments
    "CS_FETCH_SOURCE",                // fetches data from the indirect source addressing
    "CS_FETCH_SOURCE_HIGH", 
    "CS_FETCH_DESTINATION",           // fetches data from the indirect destination addressing
    "CS_FETCH_DESTINATION_HIGH", 
    "CS_EXECUTE",                     // processes instruction and saves intermediate result for possible writeback
    "CS_WRITEBACK_LOW",                   // writes result back to memory
    "CS_WRITEBACK_HIGH",                   // writes result back to memory
    "CS_PUSH_LOW",                    // push and pop are unique, thats why
    "CS_PUSH_HIGH", 
    "CS_POP_LOW", 
    "CS_POP_HIGH", 
    "CS_POPSR_LOW", 
    "CS_POPSR_HIGH", 
    "CS_RET_LOW", 
    "CS_RET_HIGH", 

    "CS_INTERRUPT_PUSH_PC_HIGH", 
    "CS_INTERRUPT_PUSH_PC_LOW", 
    "CS_INTERRUPT_FETCH_IRQ_VECTOR_LOW", 
    "CS_INTERRUPT_FETCH_IRQ_VECTOR_HIGH", 
    "CS_INTERRUPT_JUMP", 

    "CS_HALT",                    // halts all execution indefinitely
    "CS_SLEEP", 

    "CS_EXCEPTION", 
};


CPU_t* cpu_create(void) {
    CPU_t* cpu = malloc(sizeof(CPU_t));
    if (!cpu) return NULL;  // Always check for malloc failure

    // Zero out the entire CPU structure
    memset(cpu, 0, sizeof(CPU_t));

    cpu->device = device_create(DT_CPU);

    // Explicitly reset the status register
    cpu->regs.sr.value = 0x0000;

    cpu->clock = 0ULL;

    //cpu->regs.pc = cpu->memory_layout.segment_code;
    cpu->regs.sp = SEGMENT_STACK + 1;        // sp always writes to the byte below, so we need to start one byte higher

    cpu->state = CS_FETCH_INSTRUCTION;

    cpu->intermediate.extension_index = 0;

    return cpu;
}


void cpu_delete(CPU_t** cpu) {
    if (!cpu) {return;}
    cache_delete(&(*cpu)->cache);
    free(*cpu);
    *cpu = NULL;
}

void cpu_mount_cache(CPU_t* cpu, Cache_t* cache) {
    cpu->cache = cache;
}


/* 
Returns 1 if the data has been successfully fetched, else 0. The result will be put in the data pointer
First it looks through cache, if its not there, it sends a request to ram
*/
int cpu_read_memory(CPU_t* cpu, uint16_t address, uint8_t *data) {
    #ifdef _CPU_DEEP_DEBUG_
    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): Attempting to request memory at address 0x%.4x", cpu->clock, cpu->state, cpu->device.device_state, address);
    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): Checking cache first", cpu->clock, cpu->state, cpu->device.device_state);
    #endif
    if (!cpu->regs.sr.NC) {
        if (cache_read(cpu->cache, address, data)) return 1;
    }
    #ifdef _CPU_DEEP_DEBUG_
    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): \tCache miss", cpu->clock, cpu->state, cpu->device.device_state);
    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): Checking device response", cpu->clock, cpu->state, cpu->device.device_state);
    #endif
    if (cpu->device.processed) {
        if (cpu->device.address != address) {
            #ifdef _CPU_DEEP_DEBUG_
            log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): \tThe device responded with the wrong address. Making new request [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, __FILE__, __LINE__);
            #endif
            cpu->device.address = address;
            cpu->device.processed = 0;
            cpu->device.device_state = DS_FETCH;
            return 0;
        }
        #ifdef _CPU_DEEP_DEBUG_
        log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): \tDevice responded", cpu->clock, cpu->state, cpu->device.device_state);
        #endif
        uint64_t response = cpu->device.data;
        cpu->device.processed = 0;
        cpu->device.device_state = DS_IDLE;

        #ifdef _CPU_DEEP_DEBUG_
        log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): Requesting write to cache", cpu->clock, cpu->state, cpu->device.device_state);
        #endif
        if (cpu->regs.sr.NC) {
            cache_invalidate(cpu->cache, address);
        } else {
            cache_write(cpu->cache, (cpu->device.address & 0xfff8), (uint8_t*) &response, sizeof(response));
        }

        *data = *(((uint8_t*) &response) + (address & 0x0007));
        #ifdef _CPU_DEEP_DEBUG_
        log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): Data %.2x from Address %.4x found in reply in device", cpu->clock, cpu->state, cpu->device.device_state, *data, cpu->device.address);
        #endif
        return 1;
    }

    #ifdef _CPU_DEEP_DEBUG_
    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): \tNo device response. Making request", cpu->clock, cpu->state, cpu->device.device_state);
    #endif
        if (cpu->device.device_state != DS_IDLE) {
        #ifdef _CPU_DEEP_DEBUG_
        log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): \t\tDevice is not idle, cannot make request", cpu->clock, cpu->state, cpu->device.device_state);
        #endif
        return 0;
    }
    cpu->device.address = address;
    cpu->device.processed = 0;
    cpu->device.device_state = DS_FETCH;

    return 0;
}


int cpu_write_memory(CPU_t* cpu, uint16_t address, uint8_t data) {
    #ifdef _CPU_DEEP_DEBUG_
    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): Attempting to write data 0x%.2x at address 0x%.4x", cpu->clock, cpu->state, cpu->device.device_state, data, address);
    #endif
                                
    if (cpu->device.processed) {
        #ifdef _CPU_DEEP_DEBUG_
        log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): Update went through", cpu->clock, cpu->state, cpu->device.device_state);
        #endif
        cpu->device.processed = 0;
        cpu->device.device_state = DS_IDLE;
        
        return 1;
    }

    #ifdef _CPU_DEEP_DEBUG_
    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): \tNo device response. Making request", cpu->clock, cpu->state, cpu->device.device_state);
    #endif
    if (cpu->device.device_state != DS_IDLE) {
        #ifdef _CPU_DEEP_DEBUG_
        log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): \t\tDevice is not idle, cannot make request", cpu->clock, cpu->state, cpu->device.device_state);
        #endif
        return 0;
    }
    cpu->device.address = address;
    cpu->device.data = data;
    cpu->device.processed = 0;
    cpu->device.device_state = DS_STORE;

    int accept_dirty_write = 0;
    if (!cpu->regs.sr.NC) {
        accept_dirty_write = cache_write(cpu->cache, cpu->device.address, (uint8_t*) &data, 1);
    }
    return accept_dirty_write;
}


void cpu_update_status_register(CPU_t* cpu, uint16_t result) {
    cpu->regs.sr.Z = (result == 0);
    cpu->regs.sr.L = (result >> 15); // ((int16_t) result < 0)
    cpu->regs.sr.UL = 0;
    cpu->regs.sr.FL = (result >> 15);
    cpu->regs.sr.DL = (result >> 15);
    cpu->regs.sr.LL = (result >> 15);
}

void cpu_clock(CPU_t* cpu) {
    #ifdef _CPU_DEEP_DEBUG_
    log_msg(LP_DEBUG, "CS %d, DS %d", cpu->state, cpu->device.device_state);

    log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Checking for interrupt", cpu->clock, cpu->state, cpu->device.device_state);
    #endif
    if (cpu->device.device_state == DS_INTERRUPT) {
        #ifdef _CPU_DEBUG_
        log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): PC %.4x - interrupt on CS %d, irqid %d", cpu->clock, cpu->state, cpu->device.device_state, cpu->regs.pc, cpu->state, cpu->device.address);
        #endif
        
        if (!cpu->regs.sr.MI && !cpu->regs.sr.MNI) {
            cpu->regs.pc = cpu->intermediate.previous_pc;
            cpu->regs.sp = cpu->intermediate.previous_sp;
            cpu->state = CS_INTERRUPT_PUSH_PC_HIGH;
            cpu->intermediate.irq_id = cpu->device.address;
        }
        cpu->device.device_state = DS_IDLE;
    }

    switch (cpu->state) {

        case CS_FETCH_INSTRUCTION:
            {
                CS_FETCH_INSTRUCTION:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Fetching instruction", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 0;
                uint16_t address = cpu->regs.pc;
                if (cpu->intermediate.extension_index == 0) { // This check prevents prev values from updating when iterating over extension prefixes, keeping the prev at the base of the instruction. 
                    cpu->intermediate.previous_pc = cpu->regs.pc;
                    cpu->intermediate.previous_sp = cpu->regs.sp;
                }
                uint8_t data;
                int success = cpu_read_memory(cpu, address, &data);
                if (success) {
                    // ok, we got the data for the instruction, saving it intermediatly
                    cpu->regs.sr.NC = (data & 0x80) != 0;
                    cpu->intermediate.instruction = data & 0x7F;

                    if (cpu->intermediate.instruction == EXT) {
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_CRITICAL, "CPU (C:%d CS:%d DS:%d): Fetch was successful, loaded EXT instruction, fetching next byte...", cpu->clock, cpu->state, cpu->device.device_state);
                        #endif
                        cpu->regs.pc ++;
                        cpu->intermediate.extension_index ++;
                        break;
                    }

                    cpu->intermediate.instruction += (cpu->intermediate.extension_index * 0x80);
                    #ifdef _CPU_DEEP_DEBUG_
                    log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Fetch was successful, loaded instruction %s (%d)", cpu->clock, cpu->state, cpu->device.device_state, instruction_encoding[cpu->intermediate.instruction].instruction_string, cpu->intermediate.instruction);
                    #endif
                    cpu->intermediate.argument_count = instruction_encoding[cpu->intermediate.instruction].argument_count;

                    if (cpu->intermediate.instruction < INSTRUCTION_COUNT) {
                        cpu->last_instruction = (CPU_INSTRUCTION_MNEMONIC_t) cpu->intermediate.instruction;
                        #ifdef _CPU_DEBUG_
                        if (cpu->intermediate.argument_count == 0) {
                            log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): PC %.4x - instruction (argc:0): %s - nc: %d - sp: %.4x", 
                                cpu->clock, cpu->state, cpu->device.device_state, 
                                cpu->regs.pc, 
                                instruction_encoding[cpu->intermediate.instruction].instruction_string, 
                                cpu->regs.sr.NC, 
                                cpu->regs.sp
                            );
                        }
                        #endif
                    } else {
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): Unknown instruction [%d, nc:%d, PC: 0x%.4x] [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.instruction, cpu->regs.sr.NC, cpu->regs.pc - 1, __FILE__, __LINE__);
                        #endif
                        cpu->state = CS_EXCEPTION;
                        break;
                    }

                    cpu->intermediate.extension_index = 0;
                    if (cpu->intermediate.argument_count == 0) {
                        cpu->regs.pc ++;
                        cpu->state = CS_EXECUTE;
                        goto CS_EXECUTE;
                    } else {
                        cpu->state = CS_FETCH_ADDRESSING_MODES;
                        cpu->regs.pc ++;
                        goto CS_FETCH_ADDRESSING_MODES;
                    }
                } else {
                    #ifdef _CPU_DEEP_DEBUG_
                    log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Fetch was unsuccessful", cpu->clock, cpu->state, cpu->device.device_state);
                    #endif
                }
            }
            break;
        
        case CS_FETCH_ADDRESSING_MODES:
            {
                CS_FETCH_ADDRESSING_MODES:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Fetching addressing modes", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 0;
                uint16_t address = cpu->regs.pc;
                uint8_t data;
                int success = cpu_read_memory(cpu, address, &data);
                if (success) {
                    #ifdef _CPU_DEEP_DEBUG_
                    log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Fetch was successful", cpu->clock, cpu->state, cpu->device.device_state);
                    #endif
                    // ok, we got the data for the instruction, saving it intermediatly
                    cpu->intermediate.addressing_mode.value = data;

                    if (cpu->intermediate.argument_count == 2) {
                        #ifdef _CPU_DEBUG_
                            log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): PC %.4x - instruction (argc:2): %s %s, %s - nc: %d - sp: %.4x", 
                                cpu->clock, cpu->state, cpu->device.device_state, 
                                cpu->regs.pc - 1, 
                                instruction_encoding[cpu->intermediate.instruction].instruction_string, 
                                cpu_reduced_addressing_mode_string[cpu->intermediate.addressing_mode.addressing_mode_reduced], 
                                cpu_extended_addressing_mode_string[cpu->intermediate.addressing_mode.addressing_mode_extended], 
                                cpu->regs.sr.NC, 
                                cpu->regs.sp
                            );
                        #endif
                        if (cpu->intermediate.addressing_mode.addressing_mode_reduced == ADMR_NONE || cpu->intermediate.addressing_mode.addressing_mode_extended == ADMX_NONE) {
                            #ifdef _CPU_DEEP_DEBUG_
                            log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): Encountered an invalid instruction [admr or admx is none] [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, __FILE__, __LINE__);
                            #endif
                            cpu->state = CS_EXCEPTION;
                        }
                    } else {
                        if (instruction_encoding[cpu->intermediate.instruction].single_operant_writeback) {
                            #ifdef _CPU_DEBUG_
                                log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): PC %.4x - instruction (argc:1 single_operant_writeback): %s %s - nc: %d - sp: %.4x", 
                                    cpu->clock, cpu->state, cpu->device.device_state, 
                                    cpu->regs.pc - 1, 
                                    instruction_encoding[cpu->intermediate.instruction].instruction_string, 
                                    cpu_reduced_addressing_mode_string[cpu->intermediate.addressing_mode.addressing_mode_reduced], 
                                    cpu->regs.sr.NC, 
                                    cpu->regs.sp
                                );
                            #endif
                            if (cpu->intermediate.addressing_mode.addressing_mode_reduced == ADMR_NONE) {
                                #ifdef _CPU_DEEP_DEBUG_
                                log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): Encountered an invalid instruction [admr is none] [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, __FILE__, __LINE__);
                                #endif
                                cpu->state = CS_EXCEPTION;
                            }
                        } else {
                            #ifdef _CPU_DEBUG_
                                log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): PC %.4x - instruction (argc:1): %s %s - nc: %d - sp: %.4x", 
                                    cpu->clock, cpu->state, cpu->device.device_state, 
                                    cpu->regs.pc - 1, 
                                    instruction_encoding[cpu->intermediate.instruction].instruction_string, 
                                    cpu_extended_addressing_mode_string[cpu->intermediate.addressing_mode.addressing_mode_extended], 
                                    cpu->regs.sr.NC, 
                                    cpu->regs.sp
                                );
                            #endif
                            if (cpu->intermediate.addressing_mode.addressing_mode_extended == ADMX_NONE) {
                                #ifdef _CPU_DEEP_DEBUG_
                                log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): Encountered an invalid instruction [admx is none] [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, __FILE__, __LINE__);
                                #endif
                                
                                cpu->state = CS_EXCEPTION;
                            }
                        }
                    }
                    
                    // here check how many bytes to load for 
                    cpu->intermediate.argument_bytes_to_load = 0;
                    if (cpu->intermediate.argument_count == 2) {
                        cpu->intermediate.argument_bytes_to_load = 
                            cpu_reduced_addressing_mode_bytes[cpu->intermediate.addressing_mode.addressing_mode_reduced] +
                            cpu_extended_addressing_mode_bytes[cpu->intermediate.addressing_mode.addressing_mode_extended];
                    } else if (cpu->intermediate.argument_count == 1) {
                        if (instruction_encoding[cpu->intermediate.instruction].single_operant_writeback) {
                            cpu->intermediate.argument_bytes_to_load = cpu_reduced_addressing_mode_bytes[cpu->intermediate.addressing_mode.addressing_mode_reduced];
                        } else {
                            cpu->intermediate.argument_bytes_to_load = cpu_extended_addressing_mode_bytes[cpu->intermediate.addressing_mode.addressing_mode_extended];
                        }
                    }

                    cpu->regs.pc ++;

                    if (cpu->intermediate.argument_bytes_to_load == 0) {
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): No bytes to fetch, skipping to CS_COMPUTE_ADDRESS");
                        #endif
                        cpu->state = CS_COMPUTE_ADDRESS;
                        goto CS_COMPUTE_ADDRESS;
                        break;
                    }

                    #ifdef _CPU_DEEP_DEBUG_
                    log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Addressing modes require %d bytes for arguments", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_bytes_to_load);
                    #endif
                                
                    cpu->intermediate.argument_data_raw_index = 0;
                    cpu->state = CS_FETCH_ARGUMENT_BYTES;
                    goto CS_FETCH_ARGUMENT_BYTES;
                } else {
                    #ifdef _CPU_DEEP_DEBUG_
                    log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Fetch was unsuccessful", cpu->clock, cpu->state, cpu->device.device_state);
                    #endif
                }
            }
            break;
        
        case CS_FETCH_ARGUMENT_BYTES: 
            {
                CS_FETCH_ARGUMENT_BYTES:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Fetching all argument bytes", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 0;
                uint8_t data;
                int success = cpu_read_memory(cpu, cpu->regs.pc, &data);
                if (success) {
                    #ifdef _CPU_DEEP_DEBUG_
                    log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Fetched byte %d/%d [0x%.2x]", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_data_raw_index + 1, cpu->intermediate.argument_bytes_to_load, data);
                    #endif
                    cpu->intermediate.argument_data_raw[cpu->intermediate.argument_data_raw_index] = data;
                    cpu->intermediate.argument_data_raw_index ++;
                    cpu->regs.pc ++;

                    if (cpu->intermediate.argument_data_raw_index >= cpu->intermediate.argument_bytes_to_load) {
                        int admc;
                        if (!instruction_encoding[cpu->intermediate.instruction].single_operant_writeback) {
                            admc = cpu_extended_addressing_mode_category[cpu->intermediate.addressing_mode.addressing_mode_extended];
                        } else {
                            admc = cpu_reduced_addressing_mode_category[cpu->intermediate.addressing_mode.addressing_mode_reduced];
                        }

                        // if its only for admx, then skip to fetch source
                        switch (admc) {
                            case ADMC_IND:
                                cpu->state = CS_COMPUTE_ADDRESS;
                                goto CS_COMPUTE_ADDRESS;
                                break;
                            case ADMC_IMM:
                                #ifdef _CPU_DEEP_DEBUG_
                                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): admc is not indirect, skipping CS_COMPUTE_ADDRESS", cpu->clock, cpu->state, cpu->device.device_state);
                                #endif
                                cpu->state = CS_COMPUTE_ADDRESS;//CS_FETCH_SOURCE;
                                goto CS_COMPUTE_ADDRESS;
                                break;
                            case ADMC_REG:
                                cpu->state = CS_COMPUTE_ADDRESS;//CS_FETCH_SOURCE;
                                goto CS_COMPUTE_ADDRESS;
                                break;
                            default:
                                #ifdef _CPU_DEEP_DEBUG_
                                log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): Unkown extended adm category %d [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, admc, __FILE__, __LINE__);
                                #endif
                                break;
                        }
                        break;
                    }
                }
            }
            break;
        
        case CS_COMPUTE_ADDRESS: 
            {
                CS_COMPUTE_ADDRESS:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Calculating source address from argument composition", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 0;
                int admr = cpu->intermediate.addressing_mode.addressing_mode_reduced;
                int admx = cpu->intermediate.addressing_mode.addressing_mode_extended;
                int argument_index = 0;
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): admx %s", cpu->clock, cpu->state, cpu->device.device_state, cpu_extended_addressing_mode_string[admx]);
                #endif
                cpu->intermediate.argument_count_for_admr = argument_index;
                switch (admx) {
                    case ADMX_R0:
                    case ADMX_R1:
                    case ADMX_R2:
                    case ADMX_R3:
                    case ADMX_SP:
                    case ADMX_PC:
                        // Idea, here set flag to not fetch data from this "address"
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx is not an address", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_reduced);
                        #endif
                        cpu->state = CS_FETCH_SOURCE;
                        break;
                    case ADMX_IMM16:
                        argument_index += 2;
                        cpu->state = CS_FETCH_SOURCE;
                        break;
                    
                    case ADMX_IND_R0:
                        {
                            cpu->intermediate.argument_address_extended = cpu->regs.r0;
                            #ifdef _CPU_DEEP_DEBUG_
                            log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x]", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended);
                            #endif
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;
                    
                    case ADMX_IND_R1:
                        {
                            cpu->intermediate.argument_address_extended = cpu->regs.r1;
                            #ifdef _CPU_DEEP_DEBUG_
                            log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x]", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended);
                            #endif
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;
                    
                    case ADMX_IND_R2:
                        {
                            cpu->intermediate.argument_address_extended = cpu->regs.r2;
                            #ifdef _CPU_DEEP_DEBUG_
                            log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x]", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended);
                            #endif
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;
                    
                    case ADMX_IND_R3:
                        {
                            cpu->intermediate.argument_address_extended = cpu->regs.r3;
                            #ifdef _CPU_DEEP_DEBUG_
                            log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x]", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended);
                            #endif
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;
                    
                    case ADMX_IND_SP:
                        {
                            cpu->intermediate.argument_address_extended = cpu->regs.sp;
                            #ifdef _CPU_DEEP_DEBUG_
                            log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x]", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended); 
                            #endif
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;
                    
                    case ADMX_IND_PC:
                        {
                            cpu->intermediate.argument_address_extended = cpu->regs.pc;
                            #ifdef _CPU_DEEP_DEBUG_
                            log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x]", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended); 
                            #endif
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;
                    
                    case ADMX_IND16:
                        {
                            cpu->intermediate.argument_address_extended = (uint8_t) cpu->intermediate.argument_data_raw[argument_index];
                            argument_index ++;
                            cpu->intermediate.argument_address_extended |= (cpu->intermediate.argument_data_raw[argument_index] << 8);
                            argument_index ++;
                            #ifdef _CPU_DEEP_DEBUG_
                            log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x]", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended);
                            #endif
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;
                    
                    case ADMX_IND_R0_OFFSET16:
                        {
                            cpu->intermediate.argument_address_extended = (uint8_t) cpu->intermediate.argument_data_raw[argument_index];
                            argument_index ++;
                            cpu->intermediate.argument_address_extended |= (cpu->intermediate.argument_data_raw[argument_index] << 8);
                            argument_index ++;
                            ////log_msg_inline(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x + %.4x] = ", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended, cpu->regs.r0);
                            cpu->intermediate.argument_address_extended += cpu->regs.r0;
                            //printf("[%.4x]\n", cpu->intermediate.argument_address_extended);
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;
                    
                    case ADMX_IND_R1_OFFSET16:
                        {
                            cpu->intermediate.argument_address_extended = (uint8_t) cpu->intermediate.argument_data_raw[argument_index];
                            argument_index ++;
                            cpu->intermediate.argument_address_extended |= (cpu->intermediate.argument_data_raw[argument_index] << 8);
                            argument_index ++;
                            ////log_msg_inline(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x + %.4x] = ", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended, cpu->regs.r1);
                            cpu->intermediate.argument_address_extended += cpu->regs.r1;
                            //printf("[%.4x]\n", cpu->intermediate.argument_address_extended);
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;
                    
                    case ADMX_IND_R2_OFFSET16:
                        {
                            cpu->intermediate.argument_address_extended = (uint8_t) cpu->intermediate.argument_data_raw[argument_index];
                            argument_index ++;
                            cpu->intermediate.argument_address_extended |= (cpu->intermediate.argument_data_raw[argument_index] << 8);
                            argument_index ++;
                            ////log_msg_inline(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x + %.4x] = ", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended, cpu->regs.r2);
                            cpu->intermediate.argument_address_extended += cpu->regs.r2;
                            //printf("[%.4x]\n", cpu->intermediate.argument_address_extended);
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;
                    
                    case ADMX_IND_R3_OFFSET16:
                        {
                            cpu->intermediate.argument_address_extended = (uint8_t) cpu->intermediate.argument_data_raw[argument_index];
                            argument_index ++;
                            cpu->intermediate.argument_address_extended |= (cpu->intermediate.argument_data_raw[argument_index] << 8);
                            argument_index ++;
                            ////log_msg_inline(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x + %.4x] = ", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended, cpu->regs.r3);
                            cpu->intermediate.argument_address_extended += cpu->regs.r3;
                            //printf("[%.4x]\n", cpu->intermediate.argument_address_extended);
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;
                    
                    case ADMX_IND_SP_OFFSET16:
                        {
                            cpu->intermediate.argument_address_extended = (uint8_t) cpu->intermediate.argument_data_raw[argument_index];
                            argument_index ++;
                            cpu->intermediate.argument_address_extended |= (cpu->intermediate.argument_data_raw[argument_index] << 8);
                            argument_index ++;
                            ////log_msg_inline(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x + %.4x] = ", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended, cpu->regs.sp);
                            cpu->intermediate.argument_address_extended += cpu->regs.sp;
                            //printf("[%.4x]\n", cpu->intermediate.argument_address_extended);
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;
                    
                    case ADMX_IND_PC_OFFSET16:
                        {
                            cpu->intermediate.argument_address_extended = (uint8_t) cpu->intermediate.argument_data_raw[argument_index];
                            argument_index ++;
                            cpu->intermediate.argument_address_extended |= (cpu->intermediate.argument_data_raw[argument_index] << 8);
                            argument_index ++;
                            ////log_msg_inline(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x + %.4x] = ", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended, cpu->regs.pc);
                            cpu->intermediate.argument_address_extended += cpu->regs.pc;
                            //printf("[%.4x]\n", cpu->intermediate.argument_address_extended);
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;

                    case ADMX_IND16_SCALED8_R0_OFFSET:
                        {
                            cpu->intermediate.argument_address_extended = (uint8_t) cpu->intermediate.argument_data_raw[argument_index];
                            argument_index ++;
                            cpu->intermediate.argument_address_extended |= (cpu->intermediate.argument_data_raw[argument_index] << 8);
                            argument_index ++;
                            uint8_t scaler = cpu->intermediate.argument_data_raw[argument_index];
                            ////log_msg_inline(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x + %.2x * %.4x] = ", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended, scaler, cpu->regs.r0);
                            cpu->intermediate.argument_address_extended += scaler * cpu->regs.r0;
                            //printf("[%.4x]\n", cpu->intermediate.argument_address_extended);
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;

                    case ADMX_IND16_SCALED8_R1_OFFSET:
                        {
                            cpu->intermediate.argument_address_extended = (uint8_t) cpu->intermediate.argument_data_raw[argument_index];
                            argument_index ++;
                            cpu->intermediate.argument_address_extended |= (cpu->intermediate.argument_data_raw[argument_index] << 8);
                            argument_index ++;
                            uint8_t scaler = cpu->intermediate.argument_data_raw[argument_index];
                            ////log_msg_inline(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x + %.2x * %.4x] = ", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended, scaler, cpu->regs.r1);
                            cpu->intermediate.argument_address_extended += scaler * cpu->regs.r1;
                            //printf("[%.4x]\n", cpu->intermediate.argument_address_extended);
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;

                    case ADMX_IND16_SCALED8_R2_OFFSET:
                        {
                            cpu->intermediate.argument_address_extended = (uint8_t) cpu->intermediate.argument_data_raw[argument_index];
                            argument_index ++;
                            cpu->intermediate.argument_address_extended |= (cpu->intermediate.argument_data_raw[argument_index] << 8);
                            argument_index ++;
                            uint8_t scaler = cpu->intermediate.argument_data_raw[argument_index];
                            ////log_msg_inline(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x + %.2x * %.4x] = ", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended, scaler, cpu->regs.r2);
                            cpu->intermediate.argument_address_extended += scaler * cpu->regs.r2;
                            //printf("[%.4x]\n", cpu->intermediate.argument_address_extended);
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;

                    case ADMX_IND16_SCALED8_R3_OFFSET:
                        {
                            cpu->intermediate.argument_address_extended = (uint8_t) cpu->intermediate.argument_data_raw[argument_index];
                            argument_index ++;
                            cpu->intermediate.argument_address_extended |= (cpu->intermediate.argument_data_raw[argument_index] << 8);
                            argument_index ++;
                            uint8_t scaler = cpu->intermediate.argument_data_raw[argument_index];
                            ////log_msg_inline(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x + %.2x * %.4x] = ", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended, scaler, cpu->regs.r3);
                            cpu->intermediate.argument_address_extended += scaler * cpu->regs.r3;
                            //printf("[%.4x]\n", cpu->intermediate.argument_address_extended);
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;

                    case ADMX_IND16_SCALED8_SP_OFFSET:
                        {
                            cpu->intermediate.argument_address_extended = (uint8_t) cpu->intermediate.argument_data_raw[argument_index];
                            argument_index ++;
                            cpu->intermediate.argument_address_extended |= (cpu->intermediate.argument_data_raw[argument_index] << 8);
                            argument_index ++;
                            uint8_t scaler = cpu->intermediate.argument_data_raw[argument_index];
                            ////log_msg_inline(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x + %.2x * %.4x] = ", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended, scaler, cpu->regs.sp);
                            cpu->intermediate.argument_address_extended += scaler * cpu->regs.sp;
                            //printf("[%.4x]\n", cpu->intermediate.argument_address_extended);
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;

                    case ADMX_IND16_SCALED8_PC_OFFSET:
                        {
                            cpu->intermediate.argument_address_extended = (uint8_t) cpu->intermediate.argument_data_raw[argument_index];
                            argument_index ++;
                            cpu->intermediate.argument_address_extended |= (cpu->intermediate.argument_data_raw[argument_index] << 8);
                            argument_index ++;
                            uint8_t scaler = cpu->intermediate.argument_data_raw[argument_index];
                            ////log_msg_inline(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admx base address [%.4x + %.2x * %.4x] = ", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_extended, scaler, cpu->regs.pc);
                            cpu->intermediate.argument_address_extended += scaler * cpu->regs.pc;
                            //printf("[%.4x]\n", cpu->intermediate.argument_address_extended);
                            cpu->state = CS_FETCH_SOURCE;
                        }
                        break;

                    case ADMX_NONE:
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): no admx address specified", cpu->clock, cpu->state, cpu->device.device_state);
                        #endif
                        cpu->state = CS_FETCH_DESTINATION;
                        break;

                    default:
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): unknown extended addressing mode [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, __FILE__, __LINE__);
                        #endif
                        break;
                }
                // We cant switch the oder of admr and admx to add goto skip-aheads, because of argument_index
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): admr %s", cpu->clock, cpu->state, cpu->device.device_state, cpu_reduced_addressing_mode_string[admr]);
                #endif
                switch (admr) {
                    case ADMR_R0:
                    case ADMR_R1:
                    case ADMR_R2:
                    case ADMR_R3:
                    case ADMR_SP:
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admr is not an address", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_reduced);
                        #endif
                        break;

                    case ADMR_IND16:
                        cpu->intermediate.argument_address_reduced = (uint8_t) cpu->intermediate.argument_data_raw[argument_index];
                        argument_index ++;
                        cpu->intermediate.argument_address_reduced |= (cpu->intermediate.argument_data_raw[argument_index] << 8);
                        //argument_index ++;
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admr address [%.4x]", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_reduced);
                        #endif
                        break;

                    case ADMR_IND_R0:
                        cpu->intermediate.argument_address_reduced = cpu->regs.r0;
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): admr address [%.4x]", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_reduced);
                        #endif
                        break;

                    case ADMR_NONE:
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): no admx address specified", cpu->clock, cpu->state, cpu->device.device_state);
                        #endif
                        //cpu->state = CS_FETCH_DESTINATION;
                        break;

                    default:
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): unknown reduced addressing mode [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, __FILE__, __LINE__);
                        #endif
                        break;
                }
            }
            break;

        case CS_FETCH_SOURCE: // only fetch data from source, nothing else
            {
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Fetching source (low) from adm address", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 0;
                int admxc = cpu_extended_addressing_mode_category[cpu->intermediate.addressing_mode.addressing_mode_extended];
                switch (admxc) {
                    case ADMC_IMM:
                        {
                            int admx = cpu->intermediate.addressing_mode.addressing_mode_extended;
                            switch (admx) {
                                case ADMX_IMM16:
                                    #ifdef _CPU_DEEP_DEBUG_
                                    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): IMM16", cpu->clock, cpu->state, cpu->device.device_state);
                                    #endif
                                    cpu->intermediate.data_address_extended = (uint8_t) cpu->intermediate.argument_data_raw[cpu->intermediate.argument_count_for_admr];
                                    cpu->intermediate.data_address_extended |= (cpu->intermediate.argument_data_raw[cpu->intermediate.argument_count_for_admr + 1] << 8);
                                    break;
                                default:
                                    #ifdef _CPU_DEEP_DEBUG_
                                    log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): unknown immediate extended addressing mode [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, __FILE__, __LINE__);
                                    #endif
                                    break;
                            }
                            if (cpu->intermediate.argument_count == 2) {
                                cpu->state = CS_FETCH_DESTINATION;
                                goto CS_FETCH_DESTINATION;
                            } else {
                                #ifdef _CPU_DEEP_DEBUG_
                                log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): Skipping destination fetching, cause only one argument", cpu->clock, cpu->state, cpu->device.device_state);
                                #endif
                                cpu->state = CS_EXECUTE;
                                goto CS_EXECUTE;
                            }
                            
                        }
                        break;
                    case ADMC_REG:
                        {
                            int admx = cpu->intermediate.addressing_mode.addressing_mode_extended;
                            switch (admx) {
                                case ADMX_R0:
                                    #ifdef _CPU_DEEP_DEBUG_
                                    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): r0", cpu->clock, cpu->state, cpu->device.device_state);
                                    #endif
                                    cpu->intermediate.data_address_extended = cpu->regs.r0;
                                    break;
                                case ADMX_R1:
                                    #ifdef _CPU_DEEP_DEBUG_
                                    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): r1", cpu->clock, cpu->state, cpu->device.device_state);
                                    #endif
                                    cpu->intermediate.data_address_extended = cpu->regs.r1;
                                    break;
                                case ADMX_R2:
                                    #ifdef _CPU_DEEP_DEBUG_
                                    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): r2", cpu->clock, cpu->state, cpu->device.device_state);
                                    #endif
                                    cpu->intermediate.data_address_extended = cpu->regs.r2;
                                    break;
                                case ADMX_R3:
                                    #ifdef _CPU_DEEP_DEBUG_
                                    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): r3", cpu->clock, cpu->state, cpu->device.device_state);
                                    #endif
                                    cpu->intermediate.data_address_extended = cpu->regs.r3;
                                    break;
                                case ADMX_SP:
                                    #ifdef _CPU_DEEP_DEBUG_
                                    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): sp", cpu->clock, cpu->state, cpu->device.device_state);
                                    #endif
                                    cpu->intermediate.data_address_extended = cpu->regs.sp;
                                    break;
                                case ADMX_PC:
                                    #ifdef _CPU_DEEP_DEBUG_
                                    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): pc", cpu->clock, cpu->state, cpu->device.device_state);
                                    #endif
                                    cpu->intermediate.data_address_extended = cpu->intermediate.previous_pc;
                                    break;
                                    
                                default:
                                    #ifdef _CPU_DEEP_DEBUG_
                                    log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): unknown register extended addressing mode [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, __FILE__, __LINE__);
                                    #endif
                                    break;
                            }
                            if (cpu->intermediate.argument_count == 2) {
                                cpu->state = CS_FETCH_DESTINATION;
                                goto CS_FETCH_DESTINATION;
                            } else {
                                #ifdef _CPU_DEEP_DEBUG_
                                log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): Skipping destination fetching, cause only one argument", cpu->clock, cpu->state, cpu->device.device_state);
                                #endif
                                cpu->state = CS_EXECUTE;
                                goto CS_EXECUTE;
                            }
                        }
                        break;
                    case ADMC_IND:
                        {
                            uint8_t data;
                            int success = cpu_read_memory(cpu, cpu->intermediate.argument_address_extended, &data);
                            if (success) {
                                cpu->intermediate.data_address_extended = (uint8_t) data;
                                cpu->state = CS_FETCH_SOURCE_HIGH;
                                goto CS_FETCH_SOURCE_HIGH;
                            }
                            break;
                        }
                    default:
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): Unkown indirect extended addressing mode category %d [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, admxc, __FILE__, __LINE__);
                        #endif
                        break;
                }
            }
            #ifdef _CPU_DEEP_DEBUG_
            log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Intermediate data_address_extended %.4x", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.data_address_extended);
            #endif
            break;
        
        case CS_FETCH_SOURCE_HIGH: // only fetch data from source, nothing else
            {
                CS_FETCH_SOURCE_HIGH:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Fetching source high from adm address", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 0;
                int admc = cpu_extended_addressing_mode_category[cpu->intermediate.addressing_mode.addressing_mode_extended];
                switch (admc) {
                    case ADMC_IND:
                        {
                            uint8_t data;
                            int success = cpu_read_memory(cpu, cpu->intermediate.argument_address_extended + 1, &data);
                            if (success) {
                                cpu->intermediate.data_address_extended |= (uint16_t)(data << 8);
                                
                                if (cpu->intermediate.argument_count == 2) {
                                    cpu->state = CS_FETCH_DESTINATION;
                                    goto CS_FETCH_DESTINATION;
                                } else {
                                    #ifdef _CPU_DEEP_DEBUG_
                                    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): Skipping destination fetching, cause only one argument", cpu->clock, cpu->state, cpu->device.device_state);
                                    #endif
                                    cpu->state = CS_EXECUTE;
                                    goto CS_EXECUTE;
                                }
                            }
                            break;
                        }
                    default:
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): Unkown indirect extended addressing mode category %d [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, admc, __FILE__, __LINE__);
                        #endif
                        break;
                }
            }
            #ifdef _CPU_DEEP_DEBUG_
            log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Intermediate data_address_extended %.4x", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.data_address_extended);
            #endif
            break;
        
        case CS_FETCH_DESTINATION: // only fetch data from destination, nothing else
            {
                CS_FETCH_DESTINATION:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Fetching destination from adm address", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 0;
                int admc = cpu_reduced_addressing_mode_category[cpu->intermediate.addressing_mode.addressing_mode_reduced];
                switch (admc) {
                    
                    case ADMC_REG:
                        {
                            int admr = cpu->intermediate.addressing_mode.addressing_mode_reduced;
                            switch (admr) {
                                case ADMR_R0:
                                    #ifdef _CPU_DEEP_DEBUG_
                                    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): r0", cpu->clock, cpu->state, cpu->device.device_state);
                                    #endif
                                    cpu->intermediate.data_address_reduced = cpu->regs.r0;
                                    break;
                                case ADMR_R1:
                                    #ifdef _CPU_DEEP_DEBUG_
                                    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): r1", cpu->clock, cpu->state, cpu->device.device_state);
                                    #endif
                                    cpu->intermediate.data_address_reduced = cpu->regs.r1;
                                    break;
                                case ADMR_R2:
                                    #ifdef _CPU_DEEP_DEBUG_
                                    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): r2", cpu->clock, cpu->state, cpu->device.device_state);
                                    #endif
                                    cpu->intermediate.data_address_reduced = cpu->regs.r2;
                                    break;
                                case ADMR_R3:
                                    #ifdef _CPU_DEEP_DEBUG_
                                    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): r3", cpu->clock, cpu->state, cpu->device.device_state);
                                    #endif
                                    cpu->intermediate.data_address_reduced = cpu->regs.r3;
                                    break;
                                case ADMR_SP:
                                    #ifdef _CPU_DEEP_DEBUG_
                                    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): sp", cpu->clock, cpu->state, cpu->device.device_state);
                                    #endif
                                    cpu->intermediate.data_address_reduced = cpu->regs.sp;
                                    break;

                                default:
                                    #ifdef _CPU_DEEP_DEBUG_
                                    log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): unknown register extended addressing mode [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, __FILE__, __LINE__);
                                    #endif
                                    break;
                            }
                            cpu->state = CS_EXECUTE;
                            goto CS_EXECUTE;
                        }
                        break;
                    case ADMC_IND:
                        {
                            uint8_t data;
                            int success = cpu_read_memory(cpu, cpu->intermediate.argument_address_reduced, &data);
                            if (success) {
                                cpu->intermediate.data_address_reduced = (uint8_t) data;
                                cpu->state = CS_FETCH_DESTINATION_HIGH;
                                goto CS_FETCH_DESTINATION_HIGH;
                            }
                            break;
                        }
                    default:
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): Unkown indirect extended addressing mode category %d [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, admc, __FILE__, __LINE__);
                        #endif
                        cpu->state = CS_EXCEPTION;
                        break;
                }
            }
            #ifdef _CPU_DEEP_DEBUG_
            log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Intermediate data_address_reduced %.4x", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.data_address_reduced);
            #endif
            break;

        case CS_FETCH_DESTINATION_HIGH: // only fetch data from destination, nothing else
            {
                CS_FETCH_DESTINATION_HIGH:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Fetching destination from adm address", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 0;
                int admc = cpu_reduced_addressing_mode_category[cpu->intermediate.addressing_mode.addressing_mode_reduced];
                switch (admc) {
                    case ADMC_IND:
                        {
                            uint8_t data;
                            int success = cpu_read_memory(cpu, cpu->intermediate.argument_address_reduced + 1, &data);
                            if (success) {
                                cpu->intermediate.data_address_reduced |= (uint16_t)(data << 8);
                                cpu->state = CS_EXECUTE;
                                goto CS_EXECUTE;
                            }
                            break;
                        }
                    default:
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): Unkown indirect extended addressing mode category %d [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, admc, __FILE__, __LINE__);
                        #endif
                        break;
                }
            }
            #ifdef _CPU_DEEP_DEBUG_
            log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Intermediate data_address_reduced %.4x", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.data_address_reduced);
            #endif
            break;
        
        // =======================================================================================
        case CS_EXECUTE: 
            {
                CS_EXECUTE:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Executing instruction and writing to intermediate result for possible writeback", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 0;
                switch (cpu->intermediate.instruction) {
                    case NOP:
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                
                    case MOV:
                        cpu->intermediate.result = cpu->intermediate.data_address_extended;
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;
                
                    case MOVB:
                        cpu->intermediate.result = (cpu->intermediate.data_address_extended & 0x00ff) | (cpu->intermediate.data_address_extended << 8); // janky, just to get the behavior to be consistent between register and ram usage
                        cpu->intermediate.argument_address_reduced -= 1;
                        cpu->state = CS_WRITEBACK_HIGH;
                        goto CS_WRITEBACK_HIGH;
                        break;

                    case PUSH:
                        cpu->intermediate.result = cpu->intermediate.data_address_extended;
                        cpu->state = CS_PUSH_HIGH;
                        goto CS_PUSH_HIGH;
                        break;
                
                    case PUSHB:
                        cpu->intermediate.result = cpu->intermediate.data_address_extended;
                        cpu->state = CS_PUSH_LOW;
                        goto CS_PUSH_LOW;
                        break;

                    case POP:
                        cpu->state = CS_POP_LOW;
                        goto CS_POP_LOW;
                        break;
                
                    case POPB:
                        cpu->state = CS_POP_LOW;
                        goto CS_POP_LOW;
                        break;

                    case PUSHSR:
                        cpu->intermediate.result = cpu->regs.sr.value;
                        cpu->state = CS_PUSH_HIGH;
                        goto CS_PUSH_HIGH;
                        break;

                    case POPSR:
                        cpu->intermediate.argument_address_reduced = cpu->regs.sp;
                        cpu->state = CS_POPSR_LOW;
                        goto CS_POPSR_LOW;
                        break;
                    
                    
                    case JMP:
                        cpu->regs.pc = cpu->intermediate.data_address_extended;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case JZ:
                        if (cpu->regs.sr.Z) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case JNZ:
                        if (!cpu->regs.sr.Z) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
            
                    case CALL:
                        cpu->intermediate.result = cpu->regs.pc;
                        cpu->regs.pc = cpu->intermediate.data_address_extended;
                        cpu->state = CS_PUSH_HIGH;
                        goto CS_PUSH_HIGH;
                        break;
                    
                    case RET:
                        cpu->intermediate.argument_address_reduced = cpu->regs.sp;
                        cpu->state = CS_POP_LOW; // the part with writing to pc is taken care of in CS_POP_HIGH
                        goto CS_POP_LOW;
                        break;

                    case CMP: {
                            uint16_t a = cpu->intermediate.data_address_reduced;
                            uint16_t b = cpu->intermediate.data_address_extended;
                            cpu->regs.sr.Z = (a == b);
                            cpu->regs.sr.FZ = (a == b || (((a & 0x7fff) == 0) && ((b & 0x7fff) == 0)));
                            cpu->regs.sr.L = ((int16_t) a < (int16_t) b);
                            cpu->regs.sr.UL = (a < b);
                            cpu->regs.sr.FL = (float_from_f16(a) < float_from_f16(b));
                            cpu->regs.sr.DL = (float_from_bf16(a) < float_from_bf16(b));
                            cpu->regs.sr.LL = (long_long_from_fi16(a) < long_long_from_fi16(b));
                            cpu->instruction ++;
                            cpu->state = CS_FETCH_INSTRUCTION;
                            goto CS_FETCH_INSTRUCTION;
                        }
                        break;
                    
                    case TST: {
                            uint16_t value = cpu->intermediate.data_address_extended;
                            cpu->regs.sr.Z = (value == 0);
                            cpu->regs.sr.FZ = ((value & 0x7fff) == 0);
                            cpu->regs.sr.L = ((value & 0x8000) != 0);
                            cpu->regs.sr.UL = 0;
                            cpu->regs.sr.FL = 0;
                            cpu->regs.sr.DL = 0;
                            cpu->regs.sr.LL = 0;
                            cpu->instruction ++;
                            cpu->state = CS_FETCH_INSTRUCTION;
                            goto CS_FETCH_INSTRUCTION;
                        }
                        break;
                
                    case AND:
                        cpu->intermediate.result = cpu->intermediate.data_address_reduced & cpu->intermediate.data_address_extended;
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;
                    
                    case OR:
                        cpu->intermediate.result = cpu->intermediate.data_address_reduced | cpu->intermediate.data_address_extended;
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;
                    
                    case XOR:
                        cpu->intermediate.result = cpu->intermediate.data_address_reduced ^ cpu->intermediate.data_address_extended;
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;
                    
                    case NOT:
                        cpu->intermediate.result = ~cpu->intermediate.data_address_reduced;
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case UBS: {
                            int16_t shift = (int16_t) cpu->intermediate.data_address_extended;
                            if (shift > 0) {
                                cpu->intermediate.result = (cpu->intermediate.data_address_reduced >> shift);
                            } else {
                                cpu->intermediate.result = cpu->intermediate.data_address_reduced << (-shift);
                            }
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                        }
                        break;

                    case SBS: {
                            int16_t shift = (int16_t) cpu->intermediate.data_address_extended;
                            if (shift > 0) {
                                cpu->intermediate.result = (cpu->intermediate.data_address_reduced >> shift) | (0xffff << ((16 - shift) < 0 ? 0 : (16 - shift)));
                            } else {
                                cpu->intermediate.result = cpu->intermediate.data_address_reduced << (-shift);
                            }
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                        }
                        break;

                    case INT:
                        cpu->intermediate.irq_id = cpu->intermediate.data_address_extended;
                        cpu->state = CS_INTERRUPT_PUSH_PC_HIGH;
                        goto CS_INTERRUPT_PUSH_PC_HIGH;
                        break;

                    case HLT:
                        cpu->instruction ++;
                        cpu->state = CS_HALT;
                        break;

                    case LEA:
                        cpu->intermediate.result = cpu->intermediate.argument_address_extended;
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case ADD:
                        cpu->intermediate.result = (int16_t) cpu->intermediate.data_address_reduced + (int16_t) cpu->intermediate.data_address_extended;
                        cpu->regs.sr.AO = ((uint32_t) cpu->intermediate.data_address_reduced + (uint32_t) cpu->intermediate.data_address_extended) > 0xffff;
                        cpu->regs.sr.SC = ((int16_t) cpu->intermediate.data_address_reduced & 0x8000) != ((int16_t) cpu->intermediate.result & 0x8000);
                        cpu->regs.sr.LSC = ((int16_t) cpu->intermediate.data_address_reduced & 0x0080) != ((int16_t) cpu->intermediate.result & 0x0080);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case SUB:
                        cpu->intermediate.result = (int16_t) cpu->intermediate.data_address_reduced - (int16_t) cpu->intermediate.data_address_extended;
                        cpu->regs.sr.AO = ((int32_t) cpu->intermediate.data_address_reduced - (int32_t) cpu->intermediate.data_address_extended) < 0;
                        cpu->regs.sr.SC = ((int16_t) cpu->intermediate.data_address_reduced & 0x8000) != ((int16_t) cpu->intermediate.result & 0x8000);
                        cpu->regs.sr.LSC = ((int16_t) cpu->intermediate.data_address_reduced & 0x0080) != ((int16_t) cpu->intermediate.result & 0x0080);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case NEG:
                        cpu->intermediate.result = ~cpu->intermediate.data_address_reduced + 1;
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case ABS: {
                        cpu->intermediate.result = cpu->intermediate.data_address_reduced;
                        if ((int16_t) cpu->intermediate.result < 0) {
                            cpu->intermediate.result = ~cpu->intermediate.data_address_reduced + 1;
                        }
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;
                    }

                    case INC:
                        cpu->intermediate.result = cpu->intermediate.data_address_reduced + 1;
                        cpu->regs.sr.AO = cpu->intermediate.result == 0;
                        cpu->regs.sr.SC = ((int16_t) cpu->intermediate.data_address_reduced & 0x8000) != ((int16_t) cpu->intermediate.result & 0x8000);
                        cpu->regs.sr.LSC = ((int16_t) cpu->intermediate.data_address_reduced & 0x0080) != ((int16_t) cpu->intermediate.result & 0x0080);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case DEC:
                        cpu->intermediate.result = cpu->intermediate.data_address_reduced - 1;
                        cpu->regs.sr.AO = cpu->intermediate.result == 0xffff;
                        cpu->regs.sr.SC = ((int16_t) cpu->intermediate.data_address_reduced & 0x8000) != ((int16_t) cpu->intermediate.result & 0x8000);
                        cpu->regs.sr.LSC = ((int16_t) cpu->intermediate.data_address_reduced & 0x0080) != ((int16_t) cpu->intermediate.result & 0x0080);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case SSA: {
                        int32_t tmp = (int32_t) ((int16_t) cpu->intermediate.data_address_reduced) + (int32_t) ((int16_t) cpu->intermediate.data_address_extended);
                        cpu->intermediate.result = (tmp < (int32_t)((int16_t) 0x8000)) ? 0x8000 : ((tmp > (int16_t) 0x7fff) ? 0x7fff : tmp);
                        cpu->regs.sr.AO = 0;
                        cpu->regs.sr.SC = ((int16_t) cpu->intermediate.data_address_reduced & 0x8000) != ((int16_t) cpu->intermediate.result & 0x8000);
                        cpu->regs.sr.LSC = ((int16_t) cpu->intermediate.data_address_reduced & 0x0080) != ((int16_t) cpu->intermediate.result & 0x0080);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;
                    }

                    case SSS: {
                        int32_t tmp = (int32_t) ((int16_t) cpu->intermediate.data_address_reduced) - (int32_t) ((int16_t) cpu->intermediate.data_address_extended);
                        cpu->intermediate.result = (tmp < (int32_t)((int16_t) 0x8000)) ? 0x8000 : ((tmp > (int32_t)((int16_t) 0x7fff)) ? 0x7fff : tmp);
                        cpu->regs.sr.AO = 0;
                        cpu->regs.sr.SC = ((int16_t) cpu->intermediate.data_address_reduced & 0x8000) != ((int16_t) cpu->intermediate.result & 0x8000);
                        cpu->regs.sr.LSC = ((int16_t) cpu->intermediate.data_address_reduced & 0x0080) != ((int16_t) cpu->intermediate.result & 0x0080);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;
                    }

                    case SSM: {
                        int32_t tmp = (int32_t) ((int16_t) cpu->intermediate.data_address_reduced) * (int32_t) ((int16_t) cpu->intermediate.data_address_extended);
                        cpu->intermediate.result = (tmp < (int32_t)((int16_t) 0x8000)) ? 0x8000 : ((tmp > (int16_t) 0x7fff) ? 0x7fff : tmp);
                        cpu->regs.sr.AO = 0;
                        cpu->regs.sr.SC = ((int16_t) cpu->intermediate.data_address_reduced & 0x8000) != ((int16_t) cpu->intermediate.result & 0x8000);
                        cpu->regs.sr.LSC = ((int16_t) cpu->intermediate.data_address_reduced & 0x0080) != ((int16_t) cpu->intermediate.result & 0x0080);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;
                    }
                        
                    case USA: {
                        int32_t tmp = (int32_t) cpu->intermediate.data_address_reduced + (int32_t) cpu->intermediate.data_address_extended;
                        cpu->intermediate.result = (tmp < 0) ? 0 : ((tmp > 0xffff) ? 0xffff : tmp);
                        cpu->regs.sr.AO = 0;
                        cpu->regs.sr.SC = 0;
                        cpu->regs.sr.LSC = 0;
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;
                    }

                    case USS: {
                        int32_t tmp = (int32_t) cpu->intermediate.data_address_reduced - (int32_t) cpu->intermediate.data_address_extended;
                        cpu->intermediate.result = (tmp < 0) ? 0 : ((tmp > 0xffff) ? 0xffff : tmp);
                        cpu->regs.sr.AO = 0;
                        cpu->regs.sr.SC = 0;
                        cpu->regs.sr.LSC = 0;
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;
                    }

                    case USM: {
                        int32_t tmp = (int32_t) cpu->intermediate.data_address_reduced * (int32_t) cpu->intermediate.data_address_extended;
                        cpu->intermediate.result = (tmp < 0) ? 0 : ((tmp > 0xffff) ? 0xffff : tmp);
                        cpu->regs.sr.AO = 0;
                        cpu->regs.sr.SC = 0;
                        cpu->regs.sr.LSC = 0;
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;
                    }

                    case MUL:
                        cpu->intermediate.result = (int16_t) cpu->intermediate.data_address_reduced * (int16_t) cpu->intermediate.data_address_extended;
                        cpu->regs.sr.AO = ((uint32_t) cpu->intermediate.data_address_reduced * (uint32_t) cpu->intermediate.data_address_extended) > 0xffff;
                        cpu->regs.sr.SC = ((int16_t) cpu->intermediate.data_address_reduced & 0x8000) != ((int16_t) cpu->intermediate.result & 0x8000);
                        cpu->regs.sr.LSC = ((int16_t) cpu->intermediate.data_address_reduced & 0x0080) != ((int16_t) cpu->intermediate.result & 0x0080);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case DIV:
                        if ((int16_t) cpu->intermediate.data_address_extended == 0) {
                            cpu->intermediate.result = 0;
                            cpu->regs.sr.AO = 1;
                            cpu->regs.sr.SC = 1;
                            cpu->regs.sr.LSC = 1;
                        } else {
                            cpu->intermediate.result = (int16_t) cpu->intermediate.data_address_reduced / (int16_t) cpu->intermediate.data_address_extended;
                            cpu->regs.sr.AO = 0;
                            cpu->regs.sr.SC = ((int16_t) cpu->intermediate.data_address_reduced & 0x8000) != ((int16_t) cpu->intermediate.result & 0x8000);
                            cpu->regs.sr.LSC = ((int16_t) cpu->intermediate.data_address_reduced & 0x0080) != ((int16_t) cpu->intermediate.result & 0x0080);
                        }
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case ADC:
                        cpu->intermediate.result = (int16_t) cpu->intermediate.data_address_reduced + (int16_t) cpu->intermediate.data_address_extended + cpu->regs.sr.AO;
                        cpu->regs.sr.AO = ((uint32_t) cpu->intermediate.data_address_reduced + (uint32_t) cpu->intermediate.data_address_extended) > 0xffff;
                        cpu->regs.sr.SC = ((int16_t) cpu->intermediate.data_address_reduced & 0x8000) != ((int16_t) cpu->intermediate.result & 0x8000);
                        cpu->regs.sr.LSC = ((int16_t) cpu->intermediate.data_address_reduced & 0x0080) != ((int16_t) cpu->intermediate.result & 0x0080);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case SBC:
                        cpu->intermediate.result = (int16_t) cpu->intermediate.data_address_reduced - (int16_t) cpu->intermediate.data_address_extended - cpu->regs.sr.AO;
                        cpu->regs.sr.AO = ((int32_t) cpu->intermediate.data_address_reduced - (int32_t) cpu->intermediate.data_address_extended) < 0;
                        cpu->regs.sr.SC = ((int16_t) cpu->intermediate.data_address_reduced & 0x8000) != ((int16_t) cpu->intermediate.result & 0x8000);
                        cpu->regs.sr.LSC = ((int16_t) cpu->intermediate.data_address_reduced & 0x0080) != ((int16_t) cpu->intermediate.result & 0x0080);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case JFZ:
                        if (cpu->regs.sr.FZ) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case JNFZ:
                        if (!cpu->regs.sr.FZ) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case JL:
                        if (cpu->regs.sr.L) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case JNL:
                        if (!cpu->regs.sr.L) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case JUL:
                        if (cpu->regs.sr.UL) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case JNUL:
                        if (!cpu->regs.sr.UL) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case JFL:
                        if (cpu->regs.sr.FL) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case JNFL:
                        if (!cpu->regs.sr.FL) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case JDL:
                        if (cpu->regs.sr.DL) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case JNDL:
                        if (!cpu->regs.sr.DL) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case JLL:
                        if (cpu->regs.sr.LL) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case JNLL:
                        if (!cpu->regs.sr.LL) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case JAO:
                        if (cpu->regs.sr.AO) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case JNAO:
                        if (!cpu->regs.sr.AO) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                
                    case JMI:
                        if (cpu->regs.sr.MI) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case JNMI:
                        if (!cpu->regs.sr.MI) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                
                    case JSC:
                        if (cpu->regs.sr.SC) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case JNSC:
                        if (!cpu->regs.sr.SC) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                
                    case JLSC:
                        if (cpu->regs.sr.LSC) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case JNLSC:
                        if (!cpu->regs.sr.LSC) {
                            cpu->regs.pc = cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CLZ:
                        cpu->regs.sr.Z = 0;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case SEZ:
                        cpu->regs.sr.Z = 1;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CLFZ:
                        cpu->regs.sr.FZ = 0;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case SEFZ:
                        cpu->regs.sr.FZ = 1;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CLL:
                        cpu->regs.sr.L = 0;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case SEL:
                        cpu->regs.sr.L = 1;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CLUL:
                        cpu->regs.sr.UL = 0;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case SEUL:
                        cpu->regs.sr.UL = 1;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CLFL:
                        cpu->regs.sr.FL = 0;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case SEFL:
                        cpu->regs.sr.FL = 1;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CLDL:
                        cpu->regs.sr.DL = 0;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case SEDL:
                        cpu->regs.sr.DL = 1;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CLLL:
                        cpu->regs.sr.LL = 0;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case SELL:
                        cpu->regs.sr.LL = 1;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CLAO:
                        cpu->regs.sr.AO = 0;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case SEAO:
                        cpu->regs.sr.AO = 1;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CLMI:
                        cpu->regs.sr.MI = 0;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case SEMI:
                        cpu->regs.sr.MI = 1;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CLSC:
                        cpu->regs.sr.SC = 0;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case SESC:
                        cpu->regs.sr.SC = 1;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CLLSC:
                        cpu->regs.sr.LSC = 0;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case SELSC:
                        cpu->regs.sr.LSC = 1;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case RJMP:
                        cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case RJZ:
                        if (cpu->regs.sr.Z) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case RJNZ:
                        if (!cpu->regs.sr.Z) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case RJL:
                        if (cpu->regs.sr.L) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case RJNL:
                        if (!cpu->regs.sr.L) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case RJFZ:
                        if (cpu->regs.sr.FZ) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case RJNFZ:
                        if (!cpu->regs.sr.FZ) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case RJUL:
                        if (cpu->regs.sr.UL) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case RJNUL:
                        if (!cpu->regs.sr.UL) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case RJFL:
                        if (cpu->regs.sr.FL) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case RJNFL:
                        if (!cpu->regs.sr.FL) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case RJDL:
                        if (cpu->regs.sr.DL) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case RJNDL:
                        if (!cpu->regs.sr.DL) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case RJLL:
                        if (cpu->regs.sr.LL) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case RJNLL:
                        if (!cpu->regs.sr.LL) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case RJAO:
                        if (cpu->regs.sr.AO) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case RJNAO:
                        if (!cpu->regs.sr.AO) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case RJMI:
                        if (cpu->regs.sr.MI) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case RJNMI:
                        if (!cpu->regs.sr.MI) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case RJSC:
                        if (cpu->regs.sr.SC) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case RJNSC:
                        if (!cpu->regs.sr.SC) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case RJLSC:
                        if (cpu->regs.sr.LSC) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case RJNLSC:
                        if (!cpu->regs.sr.LSC) {
                            cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case RCALL:
                        cpu->intermediate.result = cpu->regs.pc;
                        cpu->regs.pc += (int16_t) cpu->intermediate.data_address_extended;
                        cpu->state = CS_PUSH_HIGH;
                        goto CS_PUSH_HIGH;
                        break;

                    case CMOVZ:
                        if (cpu->regs.sr.Z) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVNZ:
                        if (!cpu->regs.sr.Z) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVFZ:
                        if (cpu->regs.sr.FZ) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVNFZ:
                        if (!cpu->regs.sr.FZ) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVL:
                        if (cpu->regs.sr.L) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVNL:
                        if (!cpu->regs.sr.L) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVUL:
                        if (cpu->regs.sr.UL) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVNUL:
                        if (!cpu->regs.sr.UL) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVFL:
                        if (cpu->regs.sr.FL) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVNFL:
                        if (!cpu->regs.sr.FL) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVDL:
                        if (cpu->regs.sr.DL) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVNDL:
                        if (!cpu->regs.sr.DL) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVLL:
                        if (cpu->regs.sr.LL) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVNLL:
                        if (!cpu->regs.sr.LL) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVAO:
                        if (cpu->regs.sr.AO) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVNAO:
                        if (!cpu->regs.sr.AO) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVMI:
                        if (cpu->regs.sr.MI) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVNMI:
                        if (!cpu->regs.sr.MI) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVSC:
                        if (cpu->regs.sr.SC) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVNSC:
                        if (!cpu->regs.sr.SC) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVLSC:
                        if (cpu->regs.sr.LSC) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CMOVNLSC:
                        if (!cpu->regs.sr.LSC) {
                            cpu->intermediate.result = cpu->intermediate.data_address_extended;
                            cpu->state = CS_WRITEBACK_LOW;
                            goto CS_WRITEBACK_LOW;
                            break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case CBI:
                        cpu->intermediate.result = (int16_t) ((int8_t) cpu->intermediate.data_address_reduced);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case ADDF:
                        cpu->intermediate.result = f16_add(cpu->intermediate.data_address_reduced, cpu->intermediate.data_address_extended);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case SUBF:
                        cpu->intermediate.result = f16_sub(cpu->intermediate.data_address_reduced, cpu->intermediate.data_address_extended);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case MULF:
                        cpu->intermediate.result = f16_mult(cpu->intermediate.data_address_reduced, cpu->intermediate.data_address_extended);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case DIVF:
                        cpu->intermediate.result = f16_div(cpu->intermediate.data_address_reduced, cpu->intermediate.data_address_extended);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case ADDD:
                        cpu->intermediate.result = bf16_add(cpu->intermediate.data_address_reduced, cpu->intermediate.data_address_extended);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case SUBD:
                        cpu->intermediate.result = bf16_sub(cpu->intermediate.data_address_reduced, cpu->intermediate.data_address_extended);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case MULD:
                        cpu->intermediate.result = bf16_mult(cpu->intermediate.data_address_reduced, cpu->intermediate.data_address_extended);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case DIVD:
                        cpu->intermediate.result = bf16_div(cpu->intermediate.data_address_reduced, cpu->intermediate.data_address_extended);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case ADDL:
                        cpu->intermediate.result = fi16_add(cpu->intermediate.data_address_reduced, cpu->intermediate.data_address_extended);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case SUBL:
                        cpu->intermediate.result = fi16_sub(cpu->intermediate.data_address_reduced, cpu->intermediate.data_address_extended);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case MULL:
                        cpu->intermediate.result = fi16_mult(cpu->intermediate.data_address_reduced, cpu->intermediate.data_address_extended);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case DIVL:
                        cpu->intermediate.result = fi16_div(cpu->intermediate.data_address_reduced, cpu->intermediate.data_address_extended);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case CIF:
                        cpu->intermediate.result = f16_from_float((float) ((int16_t) cpu->intermediate.data_address_reduced));
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case CID:
                        cpu->intermediate.result = bf16_from_float((float) ((int16_t) cpu->intermediate.data_address_reduced));
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case CIL:
                        cpu->intermediate.result = fi16_from_int(((int) cpu->intermediate.data_address_reduced));
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case CFI:
                        cpu->intermediate.result = (int16_t) float_from_f16(cpu->intermediate.data_address_reduced);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case CFD:
                        cpu->intermediate.result = bf16_from_float(float_from_f16(cpu->intermediate.data_address_reduced));
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case CFL:
                        cpu->intermediate.result = fi16_from_long_long((long long int)(float_from_f16(cpu->intermediate.data_address_reduced)));
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case CDI:
                        cpu->intermediate.result = (int16_t) float_from_bf16(cpu->intermediate.data_address_reduced);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case CDF:
                        cpu->intermediate.result = f16_from_float(float_from_bf16(cpu->intermediate.data_address_reduced));
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case CDL:
                        cpu->intermediate.result = fi16_from_long_long((long long int)(float_from_bf16(cpu->intermediate.data_address_reduced)));
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case CLI:
                        cpu->intermediate.result = (int16_t) int_from_fi16((fint16_t) cpu->intermediate.data_address_reduced);
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case CLF:
                        cpu->intermediate.result = f16_from_float((float) int_from_fi16((fint16_t) cpu->intermediate.data_address_reduced));
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case CLD:
                        cpu->intermediate.result = bf16_from_float((float) int_from_fi16((fint16_t) cpu->intermediate.data_address_reduced));
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                        break;

                    case INV:
                        cache_invalidate_all(cpu->cache);
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case FTC: {
                        // doesnt even improve performance on optimal scenraios
                        uint8_t data;
                        int success = cpu_read_memory(cpu, cpu->intermediate.data_address_extended, &data);
                        if (success) {
                            cpu->instruction ++;
                            cpu->state = CS_FETCH_INSTRUCTION;
                            goto CS_FETCH_INSTRUCTION;
                        }
                        break;
                    }

                    case HWCLOCK:
                        cpu->regs.r0 = cpu->clock & ((uint64_t) 0xffff << 0);
                        cpu->regs.r1 = cpu->clock & ((uint64_t) 0xffff << 16);
                        cpu->regs.r2 = cpu->clock & ((uint64_t) 0xffff << 32);
                        cpu->regs.r3 = cpu->clock & ((uint64_t) 0xffff << 48);
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case HWINSTR:
                        cpu->regs.r0 = cpu->instruction & ((uint64_t) 0xffff << 0);
                        cpu->regs.r1 = cpu->instruction & ((uint64_t) 0xffff << 16);
                        cpu->regs.r2 = cpu->instruction & ((uint64_t) 0xffff << 32);
                        cpu->regs.r3 = cpu->instruction & ((uint64_t) 0xffff << 48);
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case HWSLEEP:
                        cpu->state = CS_SLEEP;
                        cpu->intermediate.previous_pc = cpu->regs.pc;
                        goto CS_SLEEP;
                        break;
                    
                    // Extended instructions

                    case EXTNOP:
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    case EXTNOP2:
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;

                    default:
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): Unknown instruction [%d] [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.instruction, __FILE__, __LINE__);
                        #endif
                        cpu->instruction ++;
                        cpu->state = CS_EXCEPTION;
                        break;
                }
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): intermediate result: 0x%.4x", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.result);
                #endif
            }
            break;
        // =======================================================================================
        
        case CS_WRITEBACK_LOW: 
            {
                CS_WRITEBACK_LOW:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Writing low result back to cpu/memory", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 1;
                switch (cpu_reduced_addressing_mode_category[cpu->intermediate.addressing_mode.addressing_mode_reduced]) {
                    case ADMC_IND:
                        {
                            int success = cpu_write_memory(cpu, cpu->intermediate.argument_address_reduced, (uint8_t) (cpu->intermediate.result & 0x00ff));
                            if (success) {
                                cpu->state = CS_WRITEBACK_HIGH;
                                goto CS_WRITEBACK_HIGH;
                            }
                        }
                        break;

                    case ADMC_REG:
                        switch (cpu->intermediate.addressing_mode.addressing_mode_reduced) {
                            case ADMR_R0:
                                cpu->regs.r0 = (cpu->regs.r0 & 0x00ff) | (cpu->intermediate.result & 0xff00);
                                break;
                            case ADMR_R1:
                                cpu->regs.r1 = (cpu->regs.r1 & 0x00ff) | (cpu->intermediate.result & 0xff00);
                                break;
                            case ADMR_R2:
                                cpu->regs.r2 = (cpu->regs.r2 & 0x00ff) | (cpu->intermediate.result & 0xff00);
                                break;
                            case ADMR_R3:
                                cpu->regs.r3 = (cpu->regs.r3 & 0x00ff) | (cpu->intermediate.result & 0xff00);
                                break;
                            case ADMR_SP:
                                cpu->regs.sp = (cpu->regs.sp & 0x00ff) | (cpu->intermediate.result & 0xff00);
                                break;
                            default:
                                break;
                        }
                        //cpu->instruction ++;
                        cpu->state = CS_WRITEBACK_HIGH;
                        goto CS_WRITEBACK_HIGH;
                        break;

                    case ADMC_NONE:
                        // Here if writeback happens to admx instead of admr
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_NOTICE, "CPU (C:%d CS:%d DS:%d): Writeback to ADMX instead of ADMR", cpu->clock, cpu->state, cpu->device.device_state);
                        #endif
                        break;

                    default:
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): Unkown addressing mode category %d [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.addressing_mode.addressing_mode_reduced, __FILE__, __LINE__);
                        #endif
                        cpu->state = CS_EXCEPTION;
                        break;
                }
            }
            break;
        
        case CS_WRITEBACK_HIGH: 
            {
                CS_WRITEBACK_HIGH:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Writing high result back to memory", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 1;
                switch (cpu_reduced_addressing_mode_category[cpu->intermediate.addressing_mode.addressing_mode_reduced]) {
                    case ADMC_IND:
                        {
                            int success = cpu_write_memory(cpu, cpu->intermediate.argument_address_reduced + 1, (uint8_t) ((cpu->intermediate.result & 0xff00) >> 8));
                            if (success) {
                                cpu->instruction ++;
                                cpu->state = CS_FETCH_INSTRUCTION;
                                goto CS_FETCH_INSTRUCTION;
                            }
                        }
                        break;

                    case ADMC_REG:
                        // TODO: switch case and write to register
                        switch (cpu->intermediate.addressing_mode.addressing_mode_reduced) {
                            case ADMR_R0:
                                cpu->regs.r0 = (cpu->regs.r0 & 0xff00) | (cpu->intermediate.result & 0x00ff);
                                break;
                            case ADMR_R1:
                                cpu->regs.r1 = (cpu->regs.r1 & 0xff00) | (cpu->intermediate.result & 0x00ff);
                                break;
                            case ADMR_R2:
                                cpu->regs.r2 = (cpu->regs.r2 & 0xff00) | (cpu->intermediate.result & 0x00ff);
                                break;
                            case ADMR_R3:
                                cpu->regs.r3 = (cpu->regs.r3 & 0xff00) | (cpu->intermediate.result & 0x00ff);
                                break;
                            case ADMR_SP:
                                cpu->regs.sp = (cpu->regs.sp & 0xff00) | (cpu->intermediate.result & 0x00ff);
                                break;
                            default:
                                break;
                        }
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                        break;
                    
                    case ADMC_IMM:
                    case ADMC_NONE:
                    default:
                        #ifdef _CPU_DEEP_DEBUG_
                        log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): Unkown addressing mode category %d [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.argument_address_reduced, __FILE__, __LINE__);
                        #endif
                        break;
                }
            }
            break;
        
        case CS_PUSH_HIGH: 
            {
                CS_PUSH_HIGH:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Pushing low result", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 1;
                int success = cpu_write_memory(cpu, cpu->regs.sp - 1, (uint8_t) ((cpu->intermediate.result & 0xff00) >> 8));
                if (success) {
                    cpu->regs.sp --;
                    cpu->state = CS_PUSH_LOW;
                    goto CS_PUSH_LOW;
                }
            }
            break;
        
        case CS_PUSH_LOW: 
            {   
                CS_PUSH_LOW:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Pushing high result", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 1;
                int success = cpu_write_memory(cpu, cpu->regs.sp - 1, (uint8_t) (cpu->intermediate.result & 0x00ff));
                if (success) {
                    cpu->regs.sp --;
                    cpu->instruction ++;
                    cpu->state = CS_FETCH_INSTRUCTION;
                    goto CS_FETCH_INSTRUCTION;
                }
            }
            break;
        
        case CS_POP_LOW: 
            {
                CS_POP_LOW:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Popping low result", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 1;
                uint8_t data;
                int success = cpu_read_memory(cpu, cpu->regs.sp, &data);
                if (success) {
                    cpu->regs.sp ++;
                    cpu->intermediate.result = data;
                    #ifdef _CPU_DEEP_DEBUG_
                    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): intermediate result: %.4x", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.result);
                    #endif
                    if (cpu->intermediate.instruction == POPB) {
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                    }
                    cpu->state = CS_POP_HIGH;
                    goto CS_POP_HIGH;
                }
            }
            break;
        
        case CS_POP_HIGH: 
            {   
                CS_POP_HIGH:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Popping high result", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 1;
                uint8_t data;
                int success = cpu_read_memory(cpu, cpu->regs.sp, &data);
                if (success) {
                    cpu->regs.sp ++;
                    cpu->intermediate.result |= (uint16_t) (data << 8);
                    #ifdef _CPU_DEEP_DEBUG_
                    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): intermediate result: %.4x", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.result);
                    #endif
                    if (cpu->intermediate.instruction == RET) {
                        cpu->regs.pc = cpu->intermediate.result;
                        cpu->instruction ++;
                        cpu->state = CS_FETCH_INSTRUCTION;
                        goto CS_FETCH_INSTRUCTION;
                    } else {
                        cpu->state = CS_WRITEBACK_LOW;
                        goto CS_WRITEBACK_LOW;
                    }
                }
            }
            break;
        
        case CS_POPSR_LOW: 
            {
                CS_POPSR_LOW:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Popping low result", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 1;
                uint8_t data;
                int success = cpu_read_memory(cpu, cpu->regs.sp, &data);
                if (success) {
                    cpu->regs.sp ++;
                    cpu->regs.sr.value = (uint8_t) data;
                    #ifdef _CPU_DEEP_DEBUG_
                    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): intermediate result: %.4x", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.result);
                    #endif
                    cpu->state = CS_POPSR_HIGH;
                    goto CS_POPSR_HIGH;
                }
            }
            break;
        
        case CS_POPSR_HIGH: 
            {   
                CS_POPSR_HIGH:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Popping high result", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 1;
                uint8_t data;
                int success = cpu_read_memory(cpu, cpu->regs.sp, &data);
                if (success) {
                    cpu->regs.sp ++;
                    cpu->regs.sr.value |= (uint16_t) (data << 8);
                    #ifdef _CPU_DEEP_DEBUG_
                    log_msg(LP_DEBUG, "CPU (C:%d CS:%d DS:%d): intermediate result: %.4x", cpu->clock, cpu->state, cpu->device.device_state, cpu->intermediate.result);
                    #endif
                    cpu->state = CS_FETCH_INSTRUCTION;
                    goto CS_FETCH_INSTRUCTION;
                }
            }
            break;
        
        case CS_INTERRUPT_PUSH_PC_HIGH:
            {
                CS_INTERRUPT_PUSH_PC_HIGH:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Interrupt push pc high", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 1;
                int success = cpu_write_memory(cpu, cpu->regs.sp - 1, (uint8_t) ((cpu->regs.pc & 0xff00) >> 8));
                if (success) {
                    cpu->regs.sp --;
                    cpu->state = CS_INTERRUPT_PUSH_PC_LOW;
                    goto CS_INTERRUPT_PUSH_PC_LOW;
                }
            }
            break;
        
        case CS_INTERRUPT_PUSH_PC_LOW:
            {   
                CS_INTERRUPT_PUSH_PC_LOW:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Interrupt push pc low", cpu->clock, cpu->state, cpu->device.device_state);
                #endif
                cpu->regs.sr.MNI = 1;
                int success = cpu_write_memory(cpu, cpu->regs.sp - 1, (uint8_t) (cpu->regs.pc & 0x00ff));
                if (success) {
                    cpu->regs.sp --;
                    cpu->state = CS_INTERRUPT_FETCH_IRQ_VECTOR_LOW;
                    goto CS_INTERRUPT_FETCH_IRQ_VECTOR_LOW;
                }
            }
            break;
    
        case CS_INTERRUPT_FETCH_IRQ_VECTOR_LOW:
            {
                CS_INTERRUPT_FETCH_IRQ_VECTOR_LOW:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Interrupt fetch irq vector low (0x%.4x)", cpu->clock, cpu->state, cpu->device.device_state, SEGMENT_IRQ_TABLE + cpu->intermediate.irq_id);
                #endif
                cpu->regs.sr.MNI = 1;
                uint8_t data;
                int success = cpu_read_memory(cpu, SEGMENT_IRQ_TABLE + cpu->intermediate.irq_id, &data);
                if (success) {
                    cpu->intermediate.data_address_extended = (uint8_t) data;
                    cpu->state = CS_INTERRUPT_FETCH_IRQ_VECTOR_HIGH;
                    goto CS_INTERRUPT_FETCH_IRQ_VECTOR_HIGH;
                }
            }
            break;
    
        case CS_INTERRUPT_FETCH_IRQ_VECTOR_HIGH:
            {
                CS_INTERRUPT_FETCH_IRQ_VECTOR_HIGH:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_INFO, "CPU (C:%d CS:%d DS:%d): Interrupt fetch irq vector high (0x%.4x)", cpu->clock, cpu->state, cpu->device.device_state, SEGMENT_IRQ_TABLE + cpu->intermediate.irq_id);
                #endif
                cpu->regs.sr.MNI = 1;
                uint8_t data;
                int success = cpu_read_memory(cpu, SEGMENT_IRQ_TABLE + cpu->intermediate.irq_id + 1, &data);
                if (success) {
                    cpu->intermediate.data_address_extended |= ((uint16_t) data) << 8;
                    cpu->regs.pc = cpu->intermediate.data_address_extended;
                    cpu->instruction ++;
                    cpu->state = CS_FETCH_INSTRUCTION;
                    goto CS_FETCH_INSTRUCTION;
                }
            }
            break;

        case CS_HALT: 
            {
                cpu->regs.sr.MNI = 1;
                if (!halted) {
                    halted = 1;
                }
                //exit(1);
                break;
            }

        case CS_SLEEP: 
            {
                CS_SLEEP:
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_DEBUG, "CPU (C:%d, I:%d CS:%d DS:%d): SLEEP [%s:%d]", cpu->clock, cpu->instruction, cpu->state, cpu->device.device_state, __FILE__, __LINE__);
                #endif
                break;
            }

        case CS_EXCEPTION:
            if (!halted) {
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): EXCEPTION [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, __FILE__, __LINE__);
                #endif
                halted = 1;
            }
            break;

        default:
            if (!halted) {
                #ifdef _CPU_DEEP_DEBUG_
                log_msg(LP_ERROR, "CPU (C:%d CS:%d DS:%d): UNKNOWN STATE [%s:%d]", cpu->clock, cpu->state, cpu->device.device_state, __FILE__, __LINE__);
                #endif
                halted = 1;
            }
            break;
    }

    cpu->clock ++;
    return;
}

