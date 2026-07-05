#include "common.h"
#include <sys/stat.h>

#define BUF_SIZE 4096
char storage_dir[256];
int is_virus = 0;

void handle_store(int sock, IpcHeader header) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%d_%d.part", storage_dir, header.file_id, header.part_id);

    FILE* file = fopen(path, "wb");
    if  (!file) {
        perror("fopen failed");
        return;
    }

    char buf[BUF_SIZE];
    int left = header.data_len;
    
    while(left > 0) {
        int to_read = left;
        if (left > BUF_SIZE) {
            to_read = BUF_SIZE;
        }
        int received=recv(sock, buf, to_read, 0);
        if(received <= 0) break; 
        
        fwrite(buf, 1, received, file);

        left -= received;
    }

    fclose(file);
    printf("[STORE] Saved %d_%d (%d bytes)\n", header.file_id, header.part_id, header.data_len);    
}

void handle_get(int sock, IpcHeader request) {
    IpcHeader responce = {CMD_SUCCESS, request.file_id, request.part_id, 0};
    char path[512];
    char buf[BUF_SIZE];

    // режим для проверки плохого пира
    if (is_virus) {
        const char *virus = "Signature: Not A Virus";
        responce.data_len = strlen(virus);
        send_all(sock, &responce, sizeof(responce));
        send_all(sock, virus, responce.data_len);
        printf("[VIRUS] Sent malware\n");
        return;
    }

    snprintf(path, sizeof(path), "%s/%d_%d.part", storage_dir, request.file_id, request.part_id);
    FILE * file = fopen(path, "rb");

    if (!file) {
        responce.command = CMD_ERROR;
        send_all(sock, &responce, sizeof(responce));
        return;
    }

    fseek(file, 0, SEEK_END);
    responce.data_len = ftell(file);
    rewind(file);

    send_all(sock, &responce, sizeof(responce));

    size_t read_bytes;
    while ((read_bytes = fread(buf, 1, sizeof(buf), file)) > 0) {
        if (send_all(sock, buf, read_bytes) < 0) break;
    }
    
    fclose(file);
    printf("[UPLOAD] Sent %d_%d (%d bytes)\n", request.file_id, request.part_id, responce.data_len);
}

int main(int argc, char *argv[]) {
    if (argc < 2) {
        printf("Usage: %s <peer_id> [virus_mode]\n", argv[0]);
        return 1;
    }

    int my_unique_id = atoi(argv[1]);
    
    is_virus = 0;
    if (argc >= 3) {
        is_virus = atoi(argv[2]);
    }
    snprintf(storage_dir, sizeof(storage_dir), "peer_storage_%s", argv[1]);
    
    mkdir(storage_dir, 0777);

    if (is_virus) {
        printf("Peer %s started\nMode: VIRUS\n", argv[1]);
    } else {
        printf("Peer %s started\nMode: NORMAL\n", argv[1]);
    }

    int sock = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un addr = {AF_UNIX, SERVER_IPC_PATH};

    if (connect(sock, (struct sockaddr*)&addr, sizeof(addr)) == -1) {
        perror("Connect failed");
        return 1;
    }

    IpcHeader reg = {CMD_REGISTER, my_unique_id, 0, 0};
    if (send_all(sock, &reg, sizeof(reg)) < 0) {
        perror("Registration failed");
        return 1;
    }

    while (1) {
        IpcHeader header;
        if (recv_all(sock, &header, sizeof(header)) < 0) break;

	    switch (header.command) {
	        case CMD_STORE_PART: handle_store(sock, header); break;
	        case CMD_GET_PART: handle_get(sock, header); break;
	    }
    }

    close(sock);
    return 0;
}
