## For AI agents for developing the engine and games


The project currently is focused on using C++20 and vulkan 1.4 with deferred rendering with multithreading in mind. Also the shader language we will be using is slang
In this project we want to create a vendor agonistic engine that can be used to create games and other applications. The engine will be designed to be modular and extensible, allowing developers to easily add new features and functionality.

- For creating new files and functions use .h and .cpp 
- Always initiliaze variables
- Always use assert to test the assumptions in the code
- For changing the main utilities or Core features of the engine, create a new branch and make a pull request to the main branch. This will allow for code review and testing before merging changes into the main codebase.
- For building we will be using vcpkg and cmake 
- Always use the latest version of the engine and libraries, and keep them up to date with the latest releases.
- We will be using github actions for CI/CD
- For testing google test will be used for unit testing and integration testing.
- Always implement incrementally and test the code after each change to ensure that it is working as expected.
- UI will be imgui
- use namespace with mukki, example mukki::renderer
