#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>

#define SERVER_IPC_PATH "server.sock"
#define HTTP_PORT  8080

#define CHUNK_SIZE 4096 

#define MAX_PEERS 50
#define MAX_FILES  100

#define MAX_UPLOAD_SIZE (64 * 1024 * 1024) 
#define MAX_PARTS 16384 // 64 mb / 4096 b


typedef enum {
    CMD_ERROR  = 0,
    CMD_REGISTER = 1,
    CMD_STORE_PART= 2,
    CMD_GET_PART = 3,
    CMD_SUCCESS = 200
} IpcCommand;

typedef struct {
    int fd;
    char id_str[32];
    double reputation;
    int active;
    int unique_id;
} PeerInfo;

typedef struct { // __attribute__((packed)) СР сказал потестить
    uint8_t command;
    int32_t file_id;
    int32_t part_id;
    uint32_t data_len;  
} IpcHeader;

typedef struct {
    int id;
    char name[128];
    size_t total_size;
    int total_parts;
} FileMeta;

static int send_all(int sock,const void* data, size_t len) {
    const char* buffer_pos = (const char*)data;
    while (len > 0) {
        ssize_t sent = send(sock, buffer_pos, len, 0);
        if (sent <= 0) {
            return -1;
        }

        buffer_pos += sent;
        len -= sent;
    }
    return 0;
}

static int recv_all(int sock, void* data,size_t len) {
    char* buffer_pos = (char*)data;
    while (len > 0) {
        ssize_t received = recv(sock, buffer_pos, len, 0);
        if (received <= 0) {
            return -1;
        }

        buffer_pos += received;
        len -= received;
    }
    return 0;
}
