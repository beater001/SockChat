# LAN Chat & File Sharing (Command-Line)

A lightweight, terminal-based messaging and file-sharing utility designed for local area networks (LAN/Wi-Fi)[cite: 2]. Built from scratch using native **C/C++ Socket APIs** without high-level networking frameworks, this project demonstrates low-level network programming using both **TCP** and **UDP** protocols[cite: 2].

## Key Features
* **Peer Discovery (UDP):** Automatically broadcast and discover active clients on the same local network or across multiple local instances[cite: 2].
* **Real-Time Messaging (TCP):** Reliable, low-latency text communication via command-line interface (CLI)[cite: 2].
* **File Transfer (TCP):** Stream and share binary/text files reliably between peers with integrity verification[cite: 2].
* **Multi-Client Concurrency:** Handles simultaneous connections and I/O streams smoothly in the console[cite: 2].

## Tech Stack & Environment
* **Language:** C / C++ (Native POSIX/Winsock Socket API)[cite: 2]
* **Protocols:** TCP (reliable messaging & file transfer) & UDP (network discovery/broadcasting)[cite: 2]
* **Interface:** Command-Line Interface (Console)[cite: 2]
* **Target Environment:** 2+ machines on the same LAN/Wi-Fi or multiple local instances[cite: 2]
