#pragma once

#include "common.h"

extern FileMeta files[MAX_FILES];
extern PeerInfo peers[MAX_PEERS];
extern int file_map[MAX_FILES][MAX_PARTS];
extern int file_count;

static int next_peer(int start);
static int find_slot_by_unique_id(int target_unique_id);
static void disconnect_peer(int index);

static const char* get_type(const char* path) {
    const char *ext = strrchr(path, '.');

    if (!ext) {
        return "application/octet-stream";
    }
    if (!strcmp(ext, ".html")) {
        return "text/html";
    }
    if (!strcmp(ext, ".css")) {
        return "text/css";
    }

    return "application/octet-stream";
}

static void send_error(int fd, int code) {
    char path[64];
    snprintf(path, sizeof(path), "web/%d.html", code);

    FILE* file = fopen(path, "rb");

    if (file) {
        fseek(file, 0, SEEK_END);
        long int size = ftell(file);
        rewind(file);

        char *buffer = malloc(size);
        if(!buffer) {
            fclose(file);
            dprintf(fd, "HTTP/1.1 500 Error\r\n\r\nError 500");
            return;
        }

        fread(buffer, 1, size, file);
        fclose(file);

        dprintf(fd, "HTTP/1.1 %d Error\r\nContent-Type: text/html\r\nConnection: close\r\n\r\n", code);
        send_all(fd, buffer, size);

        free(buffer);
    } else {
        dprintf(fd, "HTTP/1.1 %d Error\r\n\r\nError %d", code, code);
    }
}

static void send_static(int fd, const char* path) {
    FILE * file = fopen(path, "rb");
    if (!file) {
        send_error(fd, 404);
        return;
    }

    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    rewind(file);

    char *buffer = malloc(size);
    if (!buffer) {
        fclose(file);
        send_error(fd, 500);
        return;
    }

    fread(buffer, 1, size, file);
    fclose(file);

    dprintf(fd, "HTTP/1.1 200 OK\r\n"
                "Content-Type: %s\r\n"
                "Content-Length: %ld\r\n"
                "Connection: close\r\n\r\n",
            get_type(path), size);
    send_all(fd, buffer, size);

    free(buffer);
}

static void api_peers(int fd) {
    dprintf(fd, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n[");
    int first = 1;
    for (int i = 0; i < MAX_PEERS; i++) {
        if (!peers[i].active) continue;

        if (!first) {
            dprintf(fd, ",");
        }

        dprintf(fd, "{\"id\": \"%s\", \"reputation\": %.2f}",
                peers[i].id_str, peers[i].reputation);
        first = 0;
    }
    dprintf(fd, "]");
}

static void api_files(int fd) {
    dprintf(fd, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n[");
    for (int i = 0; i < file_count; i++) {
        if (i > 0) {
            dprintf(fd, ",");
        }

        dprintf(fd, "{\"id\": %d, \"name\": \"%s\", \"size\": %ld, \"parts\": %d}",
                files[i].id, files[i].name, files[i].total_size, files[i].total_parts);
    }
    dprintf(fd, "]");
}

static void handle_upload(int fd,char* data, int length, char* name) {
    if  (file_count >= MAX_FILES) { send_error(fd, 503); return; }
    if (next_peer(0) == -1) { send_error(fd, 503); return; }

    int total_parts=(length + CHUNK_SIZE - 1) / CHUNK_SIZE;
    if (total_parts > MAX_PARTS) { send_error(fd, 400); return; }

    FileMeta *file = &files[file_count];
    file->id = file_count;
    if (name && *name) {
        snprintf(file->name, sizeof(file->name), "%s", name);
    } else {
        snprintf(file->name, sizeof(file->name), "%s", "unnamed.bin");
    }

    file->total_size = length;
    file->total_parts = total_parts;

    printf("[UPLOAD] %s (%d bytes, %d parts)\n", file->name, length, file->total_parts);

    int peer_index = next_peer(0);

    for (int i = 0; i < file->total_parts; i++) {
        int chunk = CHUNK_SIZE;
        if (i == file->total_parts - 1) {
            chunk = length - i*CHUNK_SIZE;
        }
        if  (peer_index == -1) {
            send_error(fd, 503);
            return;
        }

        IpcHeader header = {CMD_STORE_PART, file->id, i, chunk};

        if (send_all(peers[peer_index].fd, &header, sizeof(header)) < 0 ||
            send_all(peers[peer_index].fd, data + i*CHUNK_SIZE, chunk) < 0) {
            disconnect_peer(peer_index);
            peer_index = next_peer(peer_index);
            i--;
            continue;
        }

        file_map[file->id][i] = peers[peer_index].unique_id;
        peer_index = next_peer(peer_index + 1);
    }

    file_count++;
    dprintf(fd, "HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
}

static void handle_download(int fd, int file_id) {
    if (file_id < 0 || file_id >= file_count) {
        send_error(fd, 404);
        return;
    }

    printf("[INFO] Client requested file ID %d (%s)\n", file_id, files[file_id].name);

    for (int i = 0; i < files[file_id].total_parts; i++) {
        int unique_id = file_map[file_id][i];
        if (find_slot_by_unique_id(unique_id) == -1) {
            printf("[ERR] Download failed: Peer UID %d is offline.\n", unique_id );
            send_error(fd, 503);
            return;
        }
    }

    char *full_file_buffer = malloc(files[file_id].total_size);
    if (!full_file_buffer) {
        printf("[ERR] Server Out of Memory\n");
        send_error(fd, 500);
        return;
    }

    int download_success = 1;
    char chunk_buffer[CHUNK_SIZE + 1024];

    for (int i = 0; i < files[file_id].total_parts; i++) {
        int unique_id = file_map[file_id][i];
        int pid = find_slot_by_unique_id(unique_id);

        if (pid == -1) {
            download_success = 0;
            break;
        }

        IpcHeader request = {CMD_GET_PART, file_id, i, 0}, response;

        if (send_all(peers[pid].fd, &request, sizeof(request)) < 0 ||
            recv_all(peers[pid].fd, &response, sizeof(response)) < 0) {
            disconnect_peer(pid);
            download_success = 0;
            break;
        }

        if (response.command == CMD_ERROR) {
            printf("[ERR] Peer UID %d returned error for part %d\n", unique_id, i);
            download_success = 0;
            break;
        }

        if (response.data_len > sizeof(chunk_buffer)) {
            download_success = 0;
            break;
        }

        uint32_t received = 0;
        while(received < response.data_len) {
            ssize_t received_now = recv(peers[pid].fd, chunk_buffer + received, response.data_len - received, 0);
            if (received_now <= 0) {
                break;
            }
            received += (uint32_t)received_now;
        }

        if (received != response.data_len) {
            download_success = 0;
            break;
        }

        size_t offset = (size_t)i * CHUNK_SIZE;

        if (offset + received <= files[file_id].total_size) {
            memcpy(full_file_buffer + offset, chunk_buffer, received);
        }
    }

    if (!download_success) {
        printf("[ERR] Download interrupted.\n");
        free(full_file_buffer);
        send_error(fd, 503);
        return;
    }

    char *virus_location = memmem(full_file_buffer, files[file_id].total_size, "Not A Virus", 11);

    if (virus_location) {
        long offset = virus_location - full_file_buffer;

        int bad_part_index = offset / CHUNK_SIZE;

        printf("[SEC] Malware detected \n");

        int virus_uid = file_map[file_id][bad_part_index];
        int pid = find_slot_by_unique_id(virus_uid);

        if (pid != -1) {
            printf("[SEC] Punishing Peer UID %d (Reputation halved)\n", virus_uid);
            peers[pid].reputation *= 0.5;
        } else {
            printf("[SEC] Culprit Peer UID %d is offline, cannot punish.\n", virus_uid);
        }

        free(full_file_buffer);
        send_error(fd, 500);
        return;
    }

    dprintf(fd, "HTTP/1.1 200 OK\r\n"
                "Content-Disposition: attachment; filename=\"%s\"\r\n"
                "Content-Length: %ld\r\n"
                "Connection: close\r\n\r\n",
            files[file_id].name, files[file_id].total_size);

    send_all(fd, full_file_buffer, files[file_id].total_size);

    printf("[INFO] File ID %d sent successfully.\n", file_id);
    free(full_file_buffer);
}

static void upload_req(int fd, char* header_buffer, ssize_t n) {
    // файл приходит обычным raw body
    char *content = strstr(header_buffer, "Content-Length: ");
    int content_length = 0;
    if (content) {
        content_length = atoi(content + 16);
    }

    if (content_length <= 0 || content_length > MAX_UPLOAD_SIZE) {
        send_error(fd, 400);
        return;
    }

    char file_name[256] = {0};
    char *name = strstr(header_buffer, "X-File-Name: ");
    if (name) {
        sscanf(name + 13, "%[^\r\n]", file_name);
    }

    char *body = strstr(header_buffer, "\r\n\r\n");
    if (!body) {
        send_error(fd, 400);
        return;
    }
    body += 4;

    char *file_data = malloc(content_length);
    if (!file_data) {
        send_error(fd, 500);
        return;
    }

    int already_read = n - (body - header_buffer);
    if (already_read > 0) {
        memcpy(file_data, body, already_read);
    }

    int total = already_read;
    while (total < content_length) {
        int read_now = recv(fd, file_data + total, content_length - total, 0);
        if (read_now <= 0) {
            break;
        }
        total += read_now;
    }

    if (total == content_length) {
        handle_upload(fd, file_data, content_length, file_name);
    } else {
        send_error(fd, 400);
    }

    free(file_data);
}

static void get_req(int fd, char* path) {
    if (!strcmp(path, "/")) {
        send_static(fd, "web/files.html");
    }
    else if (!strcmp(path, "/peers_view")) {
        send_static(fd, "web/peers.html");
    }
    else if (!strcmp(path, "/upload_view")) {
        send_static(fd, "web/upload.html");
    }
    else if (!strcmp(path, "/style.css")) {
        send_static(fd, "web/style.css");
    }
    else if (!strcmp(path, "/api/peers")) {
        api_peers(fd);
    }
    else if (!strcmp(path, "/api/files")) {
        api_files(fd);
    }
    else if (!strncmp(path, "/download", 9)) {
        char *file_param = strstr(path, "file=");
        if (file_param) {
            handle_download(fd, atoi(file_param+5));
        } else {
            send_error(fd, 400);
        }
    } else {
        send_error(fd, 404);
    }
}

static void handle_http(int fd) {
    char header_buffer[4096];
    ssize_t n = recv(fd, header_buffer, sizeof(header_buffer)-1, 0);
    if (n <= 0) {
        close(fd);
        return;
    }
    header_buffer[n] = 0;

    char method[8], path[256];
    sscanf(header_buffer, "%s %s", method, path);
    printf("[HTTP] %s %s\n", method, path);

    if (strcmp(method, "POST") == 0 && strncmp(path, "/upload", 7) == 0) {
        upload_req(fd, header_buffer, n);
    }
    else if (strcmp(method, "GET") == 0) {
        get_req(fd, path);
    } else {
        send_error(fd, 400);
    }

    close(fd);
}
