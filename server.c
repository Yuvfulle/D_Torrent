#define _GNU_SOURCE

#include "common.h"
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include "server.h"

FileMeta files[MAX_FILES];
PeerInfo peers[MAX_PEERS];
int file_map[MAX_FILES][MAX_PARTS];
int file_count = 0;

static int next_peer(int start) {
    for(int i=0; i < MAX_PEERS; i++) {
        int index = (start + i) % MAX_PEERS;
        if  (peers[index].active) return index;
    }
    return -1;
}

static int find_slot_by_unique_id(int target_unique_id) {
    for (int i = 0; i < MAX_PEERS; i++) {
        if (peers[i].active && peers[i].unique_id == target_unique_id) {
            return i;
        }
    }
    return -1;
}

static void disconnect_peer(int index) {
    if (peers[index].active) {
        printf("[INFO]:Peer %s disconnected\n", peers[index].id_str);
        close(peers[index].fd);
        peers[index].active = 0;
    }
}

static int add_peer_tasks(struct pollfd* tasks, int* map, int num_tasks) {
    for(int i = 0; i < MAX_PEERS; i++) {
        if (peers[i].active) {
            tasks[num_tasks].fd = peers[i].fd;
            tasks[num_tasks].events = POLLIN | POLLHUP | POLLERR | POLLRDHUP;
            map[num_tasks++] = i;
        }
    }
    return num_tasks;
}

static void check_peers(struct pollfd* tasks, int* map, int num_tasks) {
    for (int i = 2; i < num_tasks; i++) {
        if (tasks[i].revents & (POLLHUP|POLLERR|POLLRDHUP)){
            disconnect_peer(map[i]);
        }
        else if (tasks[i].revents & POLLIN) {
            char peek_byte;
            if (recv(tasks[i].fd, &peek_byte, 1, MSG_PEEK) == 0) {
                disconnect_peer(map[i]);
            }
        }
    }
}

static void new_peer(int connection) {
    IpcHeader header;
    if (recv_all(connection, &header, sizeof(header)) < 0 || header.command != CMD_REGISTER) {
        close(connection);
        return;
    }

    int slot = -1;
    for(int i = 0; i < MAX_PEERS; i++) {
        if(!(peers[i].active)) {
            slot = i;
            break;
        }
    }

    if  (slot == -1) {
        close(connection);
        return;
    }

    int received_unique_id = header.file_id;

    peers[slot] = (PeerInfo){connection, "", 1.0, 1, received_unique_id};
    snprintf(peers[slot].id_str, 32, "Peer_%d(ID:%d)", slot, received_unique_id);

    printf("[IPC] Registered UID: %d at Slot: %d\n", received_unique_id, slot);
}

static int start_http_socket() {
    int http_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (http_fd < 0) {
        perror("HTTP socket failed");
        return -1;
    }

    int on=1;
    setsockopt(http_fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));

    struct sockaddr_in network_addres;
	network_addres.sin_family = AF_INET;
	network_addres.sin_port = htons(HTTP_PORT);
	network_addres.sin_addr.s_addr = htonl(INADDR_ANY);

    if(bind(http_fd, (struct sockaddr*)&network_addres, sizeof(network_addres)) < 0) {
        perror("HTTP bind failed");
        close(http_fd);
        return -1;
    }

    if (listen(http_fd, 10) < 0) {
        perror("HTTP listen failed");
        close(http_fd);
        return -1;
    }

    return http_fd;
}

static int start_ipc_socket() {
    int ipc_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (ipc_fd < 0) {
        perror("IPC socket failed");
        return -1;
    }

    struct sockaddr_un inner_addres = {AF_UNIX, SERVER_IPC_PATH};

    unlink(SERVER_IPC_PATH);

    if (bind(ipc_fd, (struct sockaddr*)&inner_addres, sizeof(inner_addres)) < 0) {
        perror("IPC bind failed");
        close(ipc_fd);
        return -1;
    }

    if (listen(ipc_fd, 10) < 0) {
        perror("IPC listen failed");
        close(ipc_fd);
        return -1;
    }

    return ipc_fd;
}

int main() {
    signal(SIGPIPE, SIG_IGN);

    int http_fd = start_http_socket();
    if (http_fd < 0) {
        return 1;
    }

    int ipc_fd = start_ipc_socket();
    if (ipc_fd < 0) {
        close(http_fd);
        return 1;
    }

    struct pollfd tasks[MAX_PEERS + 2];
    printf("Server started\nPort: %d\n", HTTP_PORT);

    while(1) {
        tasks[0] = (struct pollfd){http_fd, POLLIN, 0};
        tasks[1] = (struct pollfd){ipc_fd, POLLIN, 0};

	    int num_tasks = 2;
	    int map[MAX_PEERS + 2];

	    num_tasks = add_peer_tasks(tasks, map, num_tasks);

        if (poll(tasks, num_tasks, -1) < 0) {
            break;
        }

        check_peers(tasks, map, num_tasks);

        if (tasks[1].revents & POLLIN) {
            int connection = accept(ipc_fd, NULL, NULL);
            if (connection >= 0) {
                new_peer(connection);
            }
        }

        if (tasks[0].revents & POLLIN) {
            int client_fd = accept(http_fd, NULL, NULL);
            if (client_fd >= 0) {
                handle_http(client_fd);
            }
        }
    }
}
