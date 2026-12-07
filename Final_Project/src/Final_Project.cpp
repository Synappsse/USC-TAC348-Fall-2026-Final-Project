
//***********************************************************************************************************/
//
//
//Section 1: Initialization, Defenitions, and Include Statements
//
//
//***********************************************************************************************************/
#include "Particle.h"
SYSTEM_MODE(AUTOMATIC);
SYSTEM_THREAD(ENABLED);

//***********************************************************************************************************/
// Blynk configuration, if you copy this project please use your own Blynk template ID, name, and auth token
//***********************************************************************************************************/
#define BLYNK_TEMPLATE_ID "TMPL2OdTyJHF-"
#define BLYNK_TEMPLATE_NAME "Final Project"
#define BLYNK_AUTH_TOKEN "U406i38WWsQGzZvp4W4_z7iiS3mOXgHH"

//Bring in the libraries for the OLED, Blynk, and RFID scanner
#define ARDUINOJSON_ENABLE_ARDUINO_STRING 1
#include <ArduinoJson.h> //this will be used to enable our JSON communication with Losant
#include <blynk.h>
#include <MFRC522.h>
#include <SparkFunMicroOLED.h>

//***********************************************************************************************************/
//
//
//Section 2:  Pin and Variable Setup
//
//
//***********************************************************************************************************/

//**********************/
//Setup for RFID scanner
//**********************/
const int SS_PIN = A0;
const int RST_PIN = A5;

//**********************/
//Setup for buttons
//**********************/
const int BUTTON_PINS[3] = {D2, D3, D4};
const char* ITEM_IDS[3] = {"CHG001", "GLU001", "APN001"};

int selectedObject = -1; //Denotes the object currently chosen for checkout 
bool checkoutConfirmed = false; //Flag to proceed with checkout after user confirms their selection

//Button latch setup
int lastButtonReading[3] = {HIGH, HIGH, HIGH};
int buttonState[3] = {HIGH, HIGH, HIGH};

unsigned long lastButtonChange[3] = {0, 0, 0};
const unsigned long BUTTON_DEBOUNCE = 40;

//**********************/
//Setup for speaker
//**********************/
const int SPEAKER_PIN = A2;

//*******************************************/
//Setup for return sensor and cabinet status
//*******************************************/
const int RETURN_BEAM_PIN = D6;

int lastBeamState = HIGH; // "Latch" for the last state of the return sensor
bool beamWasBroken = false;//Flag to verify the current state of the return

const int CABINET_SWITCH_PIN = D5;

const unsigned long CABINET_WARNING_TIME = 10000; //This is the ms time before our system warns the user to close the cabinet after checkout confirmation
unsigned long checkoutStartedAt = 0;
bool cabinetWasOpened = false; // Tracks whether the cabinet has been opened
bool cabinetWarningOn = false; // True while the warning sound is active

// Debounce the magnetic switch
int cabinetState = HIGH;
int lastCabinetReading = HIGH;

unsigned long lastCabinetChange = 0;
const unsigned long CABINET_DEBOUNCE = 300;

//Status is used to track the current state of the item being checked out. It is used to determine whether the item is available, unavailable, or still being checked in Losant
int itemStatus = 0;
// 0 = not checked
// 1 = checking Losant
// 2 = available
// 3 = unavailable

unsigned long itemCheckStartedAt = 0; //variable to keep track of how long we have been checking item status

// Setup for checkout database synchronization
bool checkoutUpdatePending = false;
bool checkoutUpdateFailed = false;

unsigned long checkoutUpdateStartedAt = 0;
const unsigned long CHECKOUT_UPDATE_TIMEOUT = 15000;

//basic calls to later functions to keep code functioning
void showMessage(String line1, String line2, String line3);
void playAccessDenied();
void playAccessGranted();
void showCheckoutMenu();

//******************************************/
// Setup for loan timers and return modes
//******************************************/

const unsigned long LOAN_DURATION = 30000; // 30 seconds

// Each item has its own loan timer and borrower
bool loanActive[3] = {false, false, false};
unsigned long loanStartedAt[3] = {0, 0, 0};
int loanBorrower[3] = {-1, -1, -1}; // -1 means no borrower

// Prevent a user from receiving multiple penalties for the same loan
bool lateRecorded[3] = {false, false, false};

//Our device often needs to know what mode it is currently in. This variable keeps track of that
int sessionMode = 0;
// 0 = No mode selected
// 1 = Checking active loans
// 2 = Checkout mode
// 3 = Return mode
// 4 = Transaction complete
// 5 = Saving return to Losant
// 6 = Return failed, see admin


int returnItem = -1; // -1 means no item is expected for return

// Active loan lookup timer
unsigned long loanLookupStartedAt = 0;
const unsigned long LOAN_LOOKUP_TIMEOUT = 15000; // 15 seconds

// Return database synchronization
bool returnUpdatePending = false; // Waiting for confirmation from Losant
unsigned long returnUpdateStartedAt = 0;
const unsigned long RETURN_UPDATE_TIMEOUT = 15000; // 15 seconds

//**********************/
//Setup for OLED and RFID 
//**********************/
#define PIN_RESET D9
#define DC_JUMPER 1

MFRC522 mfrc522(SS_PIN, RST_PIN);
MicroOLED oled(MODE_I2C, PIN_RESET, DC_JUMPER);

/****************************************************************************
Item: User class declaration
Purpose: Creates a class for admins to oversee and manage user profiles 
****************************************************************************/
class User {
public:
    String userID; //Hold an individual user id for readability and identity management
    String rfidUID; //ID for authentication, this value is unique and held only by the individual's RFID card
    bool isLATE; //Flag for user's current loaned item. If that item is late, this flag will be on
    int lateCOUNT; //Number of times a specific user has been late. This number CAN exceed the limit of 3 if an admin overrides 

    User(String id, String uid, bool late, int count) {
        userID = id;
        rfidUID = uid;
        isLATE = late;
        lateCOUNT = count;
    }
};

/*This is an array of users with their specific data.
  The array can later be updated for dynamic allocation
  should users wish to be added. As of now, the 3 users 
  are connected to the 2 cards and 1 keychain given in 
  the TAC348 class kit.

  Secondly, this is the starting setup of the users database. 
  It is automatically updated upon startup by grabbing the
  latest information from Losant.
*/
User users[] = {
    User("USER001", "25 F5 1D E0", false, 0), 
    User("USER002", "5A C1 F3 35", true, 3), 
    User("USER003", "32 7F D0 55", false, 1)
};

const int NUM_USERS = 3;//keeps track of user amount in database. Later on, this should be changed to a dynamic allocation to allow for more users to be added
int selectedUser = -1; // keeps track of which user is currently being viewed by admin. set to -1 to prevent incorrect selection
int activeBorrower = -1; //keeps track of which user is actively attempting to borrow 
bool userRequestSent = false; //starting flag for user database request
bool accountsLoaded = false; //starting flag to check on status and validity of database transfer


//***********************************************************************************************************/
//
//
//Section 3:  Functions
//
//
//***********************************************************************************************************/

/****************************************************************************
Item: User Lookup
Purpose: Retrieves the latest user information from Losant and updates
the local user database on the P2 during startup.
****************************************************************************/
/****************************************************************************
Item: User Lookup
Purpose: Updates the local p2 user database with information from Losant
****************************************************************************/
void onUserLookup(const char *event, const char *data) {
    JsonDocument doc;//parse the json data from Losant into a document for processing

    // Make sure we received valid JSON data
    if (data == NULL || deserializeJson(doc, data)) { //developer note: deserialize only returns 0 on success, so if it returns anything else we have an error
        return;
    }

    JsonArray records = doc.as<JsonArray>();
    bool found[NUM_USERS] = {false, false,false}; //creates an array of bools to check if we found all users (with correct and complete data)
    bool savedLate[NUM_USERS] = {false, false, false}; //creates an array of bools to save the late status of each user
    int savedCount[NUM_USERS] = {0,0,0}; //creates an array of ints to save the late count of each user

    // Go through each user received from Losant
    for (int i = 0; i < records.size(); i++) {
        JsonObject record = records[i];

        // Skip incomplete or invalid user records
        if (!record["userID"].is<const char*>() || !record["isLATE"].is<bool>() || !record["lateCOUNT"].is<int>()) {
            continue;
        }

        const char* id = record["userID"];

        // Match the Losant user to our local database
        for (int j = 0; j < NUM_USERS; j++) {
            if (users[j].userID == id) { //compare the user ID from Losant to the user ID in our local database
                found[j] = true;
                savedLate[j] = record["isLATE"];
                savedCount[j] = record["lateCOUNT"];
                break;
            }
        }
    }

    // Make sure all users were found before updating. This is to prevent any errors with missing or damaged user records
    for (int i = 0; i < NUM_USERS; i++) {
        if (!found[i]) {
            return;
        }
    }

    // Update the information on the P2's local side
    for (int i = 0; i < NUM_USERS; i++) {
        users[i].isLATE = savedLate[i];
        users[i].lateCOUNT = savedCount[i];
    }

    accountsLoaded = true;//set the flag for all accounts being loaded to true so our P2 knows were ready to go
}

/****************************************************************************
Item: Item Check
Purpose: Checks the response from Losant to determine whether the selected
item is available for checkout.
****************************************************************************/
/****************************************************************************
Item: Item Check
Purpose: Checks if the selected item is available for checkout
****************************************************************************/
void onItemCheck(const char *event, const char *data) {

    if (itemStatus != 1 || activeBorrower == -1 || selectedObject == -1) {
        return;
    }

    JsonDocument doc;
    JsonObject record = doc[0];

    // Check if we received valid JSON and item information
    if (data == NULL || deserializeJson(doc, data) || !doc.is<JsonArray>() || doc.size() == 0 || !record["itemID"].is<const char*>() || !record["isAVAILABLE"].is<bool>()) {
        itemStatus = 0;
        playAccessDenied();
        showMessage("LOOKUP", "FAILED", "TRY AGAIN");
        return;
    }

    const char* itemID = record["itemID"];
    bool available = record["isAVAILABLE"];

    // Make sure we received information for the correct item
    if (String(itemID) != ITEM_IDS[selectedObject]) {
        itemStatus = 0;
        playAccessDenied();
        showMessage("LOOKUP", "FAILED", "TRY AGAIN");
        return;
    }

    if (available) {
        itemStatus = 2;
        showMessage("ITEM READY", "PRESS AGN", "TO BORROW");
    }
    else {
        itemStatus = 3;
        playAccessDenied();
        showMessage("ITEM OUT", "TRY LATER", "COLOR");
    }
}
/****************************************************************************
Item: Request Active Loan
Purpose: Checks Losant to determine whether the authenticated user already
has equipment checked out. This prevents users from checking out multiple items 
****************************************************************************/
void requestActiveLoan() {

    //checks to see if we have a valid user 
    if (activeBorrower < 0 ||
        activeBorrower >= NUM_USERS) {
        return;
    }

    //sets correct session mode for user and initializes return item to -1 to prevent accidental returns
    sessionMode = 1;
    returnItem = -1;
    loanLookupStartedAt = millis();

    //formats the request to Losant to check for active loans
    JsonDocument doc;
    doc["userID"] = users[activeBorrower].userID;
    String payload;
    serializeJson(doc, payload);

    //Serial.println("Checking active loans...");
    //Serial.println(payload);

    showMessage("CHECKING", "YOUR LOANS", "WAIT...");

    //if we are not connected or if our publish fails, we will reset the session mode and display an error message
    if (!Particle.connected() || !Particle.publish("it_loan_lookup", payload)) {
        sessionMode = 0;

        playAccessDenied();
        showMessage("CLOUD", "ERROR", "SCAN OUT");
    }
}

/****************************************************************************
Item: Active Loan Response
Purpose: Determines whether the user should enter checkout or return mode.
****************************************************************************/
void onLoanLookup(const char *event, const char *data) {

    // Ignore responses outside an active lookup
    if (sessionMode != 1 ||
        activeBorrower < 0 ||
        activeBorrower >= NUM_USERS) {
        return;
    }

    Serial.print("Loan lookup response: ");
    Serial.println(data ? data : "NULL");

    JsonDocument doc;

    // Validate the response
    if (data == NULL ||
        deserializeJson(doc, data) ||
        !doc["totalCount"].is<int>() ||
        !doc["items"].is<JsonArray>()) {

        sessionMode = 0;

        playAccessDenied();
        showMessage("LOAN", "ERROR", "SCAN OUT");

        return;
    }

    int count = doc["totalCount"].as<int>();
    JsonArray items = doc["items"].as<JsonArray>();

    // Prevent late users from entering either mode
    if (users[activeBorrower].isLATE) {

        sessionMode = 0;

        playAccessDenied();
        showMessage("ACCOUNT", "RESTRICTED", "SEE ADMIN");

        return;
    }

    // No active loans: allow checkout
    if (count == 0 && items.size() == 0) {

        sessionMode = 2;

        Serial.println("CHECKOUT MODE");

        showCheckoutMenu();

        return;
    }

    // Exactly one loan: identify the borrowed item
    if (count == 1 && items.size() == 1) {

        JsonObject record = items[0];

        if (record["itemID"].is<const char*>() &&
            record["recentUSER"].is<const char*>() &&
            record["isAVAILABLE"].is<bool>() &&
            !record["isAVAILABLE"].as<bool>() &&
            users[activeBorrower].userID ==
                record["recentUSER"].as<const char*>()) {

            String itemID = record["itemID"].as<const char*>();

            for (int i = 0; i < 3; i++) {

                if (itemID == ITEM_IDS[i]) {

                    returnItem = i;
                    sessionMode = 3;
                    beamWasBroken = false;

                    Serial.println("RETURN MODE");

                    Serial.print("Returning: ");
                    Serial.println(ITEM_IDS[i]);

                    const char* itemNames[3] = {
                        "CHARGER",
                        "GLUE",
                        "PEN"
                    };

                    showMessage(
                        "RETURN",
                        itemNames[i],
                        "DROP ITEM"
                    );

                    return;
                }
            }
        }
    }

    // Invalid database response or multiple active loans
    sessionMode = 0;
    returnItem = -1;

    Serial.println("INVALID LOAN RECORDS");

    playAccessDenied();

    showMessage("LOAN ERROR", "SEE ADMIN", "SCAN OUT");
}
/****************************************************************************
Item: Publish Checkout
Purpose: Sends the selected item and active borrower to Losant 
****************************************************************************/
void publishCheckout() {

    // Verify that a valid user and item are selected
    if (activeBorrower == -1 || selectedObject == -1 || checkoutUpdatePending || checkoutUpdateFailed) {
        return;
    }

    // Prepare the JSON data for Losant
    StaticJsonDocument<256> doc;
    doc["itemID"] = ITEM_IDS[selectedObject];
    doc["userID"] = users[activeBorrower].userID;
    String payload;
    serializeJson(doc, payload);

    // Prepare to receive a response from Losant
    checkoutUpdatePending = true;
    checkoutUpdateStartedAt = millis();

    //Serial.println("Sending checkout to Losant...");
    //Serial.println(payload);

    showMessage("SAVING", "CHECKOUT", "WAIT...");

    // Publish our checkout information
    if (!Particle.connected() || !Particle.publish("it_checkout_item", payload)) {
        checkoutUpdatePending = false;
        checkoutUpdateFailed = true;

       // Serial.println("Checkout publish failed!");
        playAccessDenied();
        showMessage("CLOUD", "ERROR", "SEE ADMIN");
    }
}

/****************************************************************************
Item: Start Loan
Purpose: Initializes the loan timer for a successfully borrowed item.
****************************************************************************/
void startLoan(int item, int borrower) {

    // Verify valid item and borrower
    if (item < 0 || item >= 3 ||
        borrower < 0 || borrower >= NUM_USERS) {

        return;
    }

    loanActive[item] = true;
    loanStartedAt[item] = millis();
    loanBorrower[item] = borrower;
    lateRecorded[item] = false;

    Serial.println("**************************");
    Serial.println("LOAN STARTED");

    Serial.print("Item: ");
    Serial.println(ITEM_IDS[item]);

    Serial.print("Borrower: ");
    Serial.println(users[borrower].userID);

    Serial.print("Loan duration (seconds): ");
    Serial.println(LOAN_DURATION / 1000);

    Serial.println("**************************");
}

/****************************************************************************
Item: Checkout Response
Purpose: Confirms that Losant successfully updated the equipment database.
****************************************************************************/
void onCheckoutUpdate(const char *event, const char *data) {

    // Ignore responses if no checkout is pending
    if (!checkoutUpdatePending) {
        return;
    }

    Serial.print("Checkout response: ");
    Serial.println(data ? data : "NULL");

    JsonDocument doc;

    // Verify that Losant successfully updated our database
    if (data == NULL ||
        deserializeJson(doc, data) ||
        !doc["success"].is<bool>() ||
        !doc["success"].as<bool>()) {

        checkoutUpdatePending = false;
        checkoutUpdateFailed = true;

        Serial.println("Checkout update failed!");

        playAccessDenied();
        showMessage("CHECKOUT", "FAILED", "SEE ADMIN");

        return;
    }

    Serial.println("CHECKOUT SUCCESSFUL!");

    Serial.print("Item: ");
    Serial.println(ITEM_IDS[selectedObject]);

    Serial.print("Borrower: ");
    Serial.println(users[activeBorrower].userID);

    // Start the timer for the borrowed item
    startLoan(selectedObject, activeBorrower);
    // Prevent additional checkouts until the user scans out
    sessionMode = 4;

    // Reset checkout variables
    checkoutUpdatePending = false;
    checkoutUpdateFailed = false;
    checkoutConfirmed = false;

    selectedObject = -1;
    itemStatus = 0;
    cabinetWasOpened = false;

    playAccessGranted();

    showMessage("CHECKOUT", "COMPLETE", "SCAN OUT");
}
/****************************************************************************
Item: Show message on OLED
Purpose: Takes inputs for OLED and prints them out
****************************************************************************/
void showMessage(String line1, String line2, String line3) {
    oled.clear(PAGE);
    oled.setCursor(0, 0);
    oled.setFontType(0);

    oled.println(line1);
    oled.println(line2);
    oled.println(line3);

    oled.display();
}

/****************************************************************************
Item: Checkout menu
Purpose: Displays the checkout menu for users to select their desired item
****************************************************************************/
void showCheckoutMenu() {
    showMessage("R:CHARGER", "G:GLUE", "B:PEN");
}

/****************************************************************************
Item: handleObjectButton
Purpose: Checks for user permissions and then allows users to try checking out
****************************************************************************/
void handleObjectButton(int item) {

    if (!accountsLoaded || activeBorrower == -1 || checkoutConfirmed || sessionMode != 2) {
        return;
    }

    // Wait for Losant to respond
    if (itemStatus == 1) {
        return;
    }

    // Prevent restricted users from borrowing
    if (users[activeBorrower].isLATE) {
        playAccessDenied();
        showMessage("ACCOUNT", "RESTRICTED", "SEE ADMIN");
        return;
    }

    // Second press: only confirm an available item
    if (selectedObject == item && itemStatus == 2) {
        checkoutConfirmed = true;
        checkoutStartedAt = millis();
        cabinetWasOpened = (cabinetState == HIGH);
        cabinetWarningOn = false;

        showMessage("TAKE ITEM", "CLOSE", "CABINET");
    }

    else {// First press: check the selected item in Losant

        selectedObject = item;
        itemStatus = 1;
        itemCheckStartedAt = millis();

        showMessage("CHECKING", "ITEM", "WAIT...");

        if (!Particle.connected() ||
            !Particle.publish("it_item_check", ITEM_IDS[item])) {

            itemStatus = 0;
            playAccessDenied();
            showMessage("CLOUD", "OFFLINE", "RETRY");
        }
    }
}

/****************************************************************************
Item: Write to user 
Purpose: Unlocks user accounts if an admin sends the unlock request 
****************************************************************************/
// Read the user selected in the Blynk app
BLYNK_WRITE(V0) {
    int choice = param.asInt();
    
    //Find the specified user in the database and set them as the selected user for admin actions
    if (choice >= 0 && choice < NUM_USERS) {
        selectedUser = choice;

        Serial.print("Admin selected: ");
        Serial.println(users[selectedUser].userID);
    }
}

//read the selected user and check to see if the restriction can be cleared
BLYNK_WRITE(V1) {
    if (!accountsLoaded) {
      Serial.println("Cannot clear restriction: accounts not loaded.");
      return;
    }
    //reqrites the parameter as an integer so we can read it
    if (param.asInt() == 1) {

        if (selectedUser >= 0 && selectedUser < NUM_USERS) { //if the selected user exists....

            // Remove the account restriction
            users[selectedUser].isLATE = false;

            Serial.print("Restriction cleared for: ");
            Serial.println(users[selectedUser].userID);

            //test to ensure late count still works
            Serial.print("Late Return Count: ");
            Serial.println(users[selectedUser].lateCOUNT);

            //update our information in Losant
            //losant webhook: https://triggers.losant.com/webhooks/PoojXddN0X6lCraRojiseg6MS_ZgqerYXxfTZZ-X
            Particle.publish("it_restriction_cleared", users[selectedUser].userID);
        }
        
        //If something went wrong just throw an error
        else {
            Serial.println("Error. Please select a user first.");
        }
    }
}


/*****************************************************************************
Item: Speaker functions
Purpose: Sets up the specific sounds for user auth feedback
*****************************************************************************/
void playAccessGranted() {
    tone(SPEAKER_PIN, 2200, 150);
}

void playAccessDenied() {
    tone(SPEAKER_PIN, 1100, 450);
}

/****************************************************************************
Item: Publish Late Penalty
Purpose: Updates the user's account in Losant after a loan expires
****************************************************************************/
void publishLatePenalty(int item, int borrower) {

    // Verify valid equipment and borrower
    if (item < 0 || item >= 3 ||
        borrower < 0 || borrower >= NUM_USERS) {
        return;
    }

    JsonDocument doc;
    doc["itemID"] = ITEM_IDS[item];
    doc["userID"] = users[borrower].userID;
    doc["isLATE"] = users[borrower].isLATE;
    doc["lateCOUNT"] = users[borrower].lateCOUNT;
    String payload;
    serializeJson(doc, payload);

    //Serial.println("Sending late penalty to Losant...");
    //Serial.println(payload);

    if (!Particle.connected() || !Particle.publish("it_loan_expired", payload)) {
        //Serial.println("Late penalty publish failed!");
    }
        
}
/****************************************************************************
Item: Check Loan Timers
Purpose: Handles all active loans 
****************************************************************************/
void checkLoanTimers() {
    for (int i = 0; i < 3; i++) {
        // Ignore items without active loans
        if (!loanActive[i]) {
            continue;
        }
        // Ignore loans already recorded as late
        if (lateRecorded[i]) {
            continue;
        }

        // Check whether the loan has expired
        if (millis() - loanStartedAt[i] >= LOAN_DURATION) {
            int borrower = loanBorrower[i];
            if (borrower < 0 || borrower >= NUM_USERS) {
                continue;
            }

            lateRecorded[i] = true; // Prevent repeated penalties
            
            // Update the user's account
            users[borrower].isLATE = true;
            users[borrower].lateCOUNT++;

            // Send this new information to Losant
            publishLatePenalty(i, borrower);

            /*
            Serial.println("**************************");
            Serial.println("LOAN EXPIRED");

            Serial.print("Overdue item: ");
            Serial.println(ITEM_IDS[i]);

            Serial.print("Borrower: ");
            Serial.println(users[borrower].userID);

            Serial.print("Late return count: ");
            Serial.println(users[borrower].lateCOUNT);

            Serial.println("ACCOUNT RESTRICTED");
            Serial.println("**************************");
            */
        }
    }
}

/****************************************************************************
Item: Late Penalty Response
Purpose: Cofnrims late update in Losant
****************************************************************************/
void onLatePenaltyUpdate(const char *event, const char *data) {

   // Serial.print("Late penalty response: ");
    //Serial.println(data ? data : "NULL");

    JsonDocument doc;
    if (data == NULL || deserializeJson(doc, data) || !doc["success"].is<bool>() || !doc["success"].as<bool>()) {
        //Serial.println("LATE PENALTY SYNC FAILED!");
        return;
    }

    //Serial.println("LATE PENALTY SAVED TO LOSANT!");
}

/****************************************************************************
Item: Publish Return
Purpose: Sends the returned equipment and borrower information to Losant
after a valid return
****************************************************************************/
void publishReturn() {

    // Verify that we are expecting a return
    if (sessionMode != 3 ||
        returnUpdatePending ||
        activeBorrower < 0 ||
        activeBorrower >= NUM_USERS ||
        returnItem < 0 ||
        returnItem >= 3) {

        return;
    }

    // Prevent late users from returning equipment
    if (users[activeBorrower].isLATE) {

        sessionMode = 0;

        playAccessDenied();
        showMessage("ACCOUNT", "RESTRICTED", "SEE ADMIN");

        return;
    }

    // Verify the local loan belongs to this borrower
    if (!loanActive[returnItem] ||
        loanBorrower[returnItem] != activeBorrower) {

        sessionMode = 6;

        Serial.println("INVALID LOCAL LOAN");

        playAccessDenied();
        showMessage("LOAN ERROR", "SEE ADMIN", "");

        return;
    }

    // Verify the loan has not expired
    if (lateRecorded[returnItem] ||
        millis() - loanStartedAt[returnItem] >= LOAN_DURATION) {

        checkLoanTimers();

        sessionMode = 0;

        playAccessDenied();
        showMessage("RETURN", "TOO LATE", "SEE ADMIN");

        return;
    }

    // Prepare the return information
    JsonDocument doc;

    doc["itemID"] = ITEM_IDS[returnItem];
    doc["userID"] = users[activeBorrower].userID;

    String payload;
    serializeJson(doc, payload);

    // Stop the loan timer immediately after physical return
    loanActive[returnItem] = false;

    // Prepare to receive confirmation from Losant
    sessionMode = 5;
    returnUpdatePending = true;
    returnUpdateStartedAt = millis();

    Serial.println("**************************");
    Serial.println("PHYSICAL RETURN DETECTED");
    Serial.println("LOAN TIMER STOPPED");
    Serial.println("Sending return to Losant...");
    Serial.println(payload);
    Serial.println("**************************");

    showMessage("SAVING", "RETURN", "WAIT...");

    // Publish return information
    if (!Particle.connected() ||
        !Particle.publish("it_return_item", payload)) {

        returnUpdatePending = false;
        sessionMode = 6;

        Serial.println("Return publish failed!");

        playAccessDenied();
        showMessage("RETURN", "FAILED", "SEE ADMIN");
    }
}

/****************************************************************************
Item: Return Response
Purpose: Confirms that Losant successfully processed the equipment return
and resets the associated loan information.
****************************************************************************/
void onReturnUpdate(const char *event, const char *data) {

    // Ignore unexpected responses
    if (!returnUpdatePending ||
        sessionMode != 5 ||
        returnItem < 0 ||
        returnItem >= 3) {

        return;
    }

    Serial.print("Return response: ");
    Serial.println(data ? data : "NULL");

    JsonDocument doc;

    // Verify that Losant successfully processed the return
    if (data == NULL ||
        deserializeJson(doc, data) ||
        !doc["success"].is<bool>() ||
        !doc["success"].as<bool>()) {

        returnUpdatePending = false;
        sessionMode = 6;

        Serial.println("RETURN UPDATE FAILED!");

        playAccessDenied();
        showMessage("RETURN", "FAILED", "SEE ADMIN");

        return;
    }

    Serial.println("**************************");
    Serial.println("RETURN SUCCESSFUL!");

    Serial.print("Returned item: ");
    Serial.println(ITEM_IDS[returnItem]);

    Serial.print("Returned by: ");
    Serial.println(users[activeBorrower].userID);

    Serial.println("**************************");

    // Reset all loan information for this item
    loanActive[returnItem] = false;
    loanStartedAt[returnItem] = 0;
    loanBorrower[returnItem] = -1;
    lateRecorded[returnItem] = false;

    // Reset return transaction variables
    returnUpdatePending = false;
    returnItem = -1;
    beamWasBroken = false;

    // Require user to log out
    sessionMode = 4;

    playAccessGranted();

    showMessage("RETURN", "COMPLETE", "SCAN OUT");
}

/****************************************************************************
Item: Webhook Response Router
Purpose: Routes Particle webhook responses to their appropriate functions
while reducing the number of required subscriptions.
****************************************************************************/
/****************************************************************************
Item: Webhook Response Router
Purpose: Routes Particle webhook responses to their appropriate functions
while reducing the number of required subscriptions.
****************************************************************************/
void onWebhookResponse(const char *event, const char *data) {

    String eventName = event;

    Serial.print("Webhook received: ");
    Serial.println(eventName);

    if (eventName.indexOf("/it_checkout_item/") >= 0) {

        onCheckoutUpdate(event, data);

    }
    else if (eventName.indexOf("/it_loan_expired/") >= 0) {

        onLatePenaltyUpdate(event, data);

    }
    else if (eventName.indexOf("/it_loan_lookup/") >= 0) {

        onLoanLookup(event, data);

    }
    else if (eventName.indexOf("/it_return_item/") >= 0) {

        onReturnUpdate(event, data);
    }
}

//***********************************************************************************************************/
//
//
//Section 4: Setup
//
//
//***********************************************************************************************************/
void setup() {
    Serial.begin(9600); 

    pinMode(SPEAKER_PIN, OUTPUT); //set the speaker pin to output so we can play sounds

    // Initialize the return sensor
    pinMode(RETURN_BEAM_PIN, INPUT);
    lastBeamState = digitalRead(RETURN_BEAM_PIN);

    Serial.println("Return sensor initialized!"); 

    //Initialize the buttons
    for (int i = 0; i < 3; i++) {
    pinMode(BUTTON_PINS[i], INPUT);
}

    //Initialize the magnetic switch
    pinMode(CABINET_SWITCH_PIN, INPUT_PULLUP); //using a pullup resistor because I forgot to use a physical one 

    cabinetState = digitalRead(CABINET_SWITCH_PIN);
    lastCabinetReading = cabinetState;

    //Initialize the RFID scanner
    mfrc522.setSPIConfig();
    mfrc522.PCD_Init();

    // Initialize the OLED screen
    oled.begin();
    oled.clear(ALL);
    oled.clear(PAGE);

    // Display the startup message
    showMessage("IT LOANS", "SCAN CARD", "");

    // Connect to Blynk for admin controls
    delay(5000); //We are using delay to prevent ANY action/commands being taken during any important processes

    // Subscribe to user and equipment lookups
    Particle.subscribe(
        "hook-response/it_users_request",
        onUserLookup
    );

    Particle.subscribe(
        "hook-response/it_item_check",
        onItemCheck
    );

    // Subscribe to all device-specific webhook responses
    bool routerSubscribed = Particle.subscribe(
        System.deviceID() + "/hook-response/",
        onWebhookResponse
    );

    Serial.print("Webhook router subscription: ");
    Serial.println(routerSubscribed ? "SUCCESS" : "FAILED");


    Serial.println("Connecting to Blynk...");
    Blynk.begin(BLYNK_AUTH_TOKEN);
    Serial.println("Blynk connection finished!");
}

//***********************************************************************************************************/
//
//
//Section 5: Loop
//
//
//***********************************************************************************************************/
void loop() {
    //starts communication with the Blynk app
    Blynk.run();

    // Monitor all active equipment loans
    checkLoanTimers();

    // Check whether Losant responded to the loan lookup
    if (sessionMode == 1 && millis() - loanLookupStartedAt >= LOAN_LOOKUP_TIMEOUT) {
        sessionMode = 0;
        //Serial.println("Loan lookup timed out!");
        playAccessDenied();
        showMessage("LOOKUP", "TIMEOUT", "SCAN OUT");
    }

    // Check whether Losant responded in time
    if (checkoutUpdatePending && millis() - checkoutUpdateStartedAt >= CHECKOUT_UPDATE_TIMEOUT) {
        checkoutUpdatePending = false;
        checkoutUpdateFailed = true;
        //Serial.println("Checkout update timed out!");
        playAccessDenied();
        showMessage("CLOUD", "TIMEOUT", "SEE ADMIN");
    }

    if (itemStatus == 1 &&
        millis() - itemCheckStartedAt > 15000) {

        itemStatus = 0;
        playAccessDenied();
        showMessage("LOOKUP", "TIMEOUT", "TRY AGAIN");
    }

        // Check whether Losant responded to the return request
    if (returnUpdatePending &&
        millis() - returnUpdateStartedAt >=
        RETURN_UPDATE_TIMEOUT) {

        returnUpdatePending = false;
        sessionMode = 6;

        Serial.println("Return update timed out!");

        playAccessDenied();

        showMessage("RETURN", "TIMEOUT", "SEE ADMIN");
    }
        // Read the magnetic cabinet switch to confirm whether it is open or closed. This is to ensure the user closes the cabinet after taking their item
        int cabinetReading = digitalRead(CABINET_SWITCH_PIN);

    if (cabinetReading != lastCabinetReading) {
        lastCabinetChange = millis();
    }

    // Only process a stable reading
    if (millis() - lastCabinetChange >= CABINET_DEBOUNCE) {

        if (cabinetReading != cabinetState) {
            cabinetState = cabinetReading;

            if (checkoutConfirmed) {
                if (cabinetState == HIGH) {
                    cabinetWasOpened = true;
                    Serial.println("CABINET OPENED");
                }

                // Cabinet was opened, and is now closed
                else if (cabinetWasOpened) {

                    Serial.println("CABINET CLOSED");

                    if (cabinetWarningOn) {
                        noTone(SPEAKER_PIN);
                        cabinetWarningOn = false;
                    }

                    // Temporarily assume item removal after
                    // the cabinet is opened and closed.

                    if (!checkoutUpdatePending && !checkoutUpdateFailed) {
                        publishCheckout();
                    }
                }
            }
        }
    }

    lastCabinetReading = cabinetReading;

    // Start warning if the cabinet remains open
    // for 10 seconds after checkout confirmation
    if (checkoutConfirmed &&
        cabinetState == HIGH &&
        millis() - checkoutStartedAt >= CABINET_WARNING_TIME &&
        !cabinetWarningOn) {

        cabinetWarningOn = true;

        Serial.println("WARNING: CLOSE THE CABINET!");

        tone(SPEAKER_PIN, 1100);
        showMessage("PLEASE", "CLOSE", "CABINET");
    }

    // Check all three equipment buttons + button latch for debounce
    for (int i = 0; i < 3; i++) {
        int reading = digitalRead(BUTTON_PINS[i]);
        if (reading != lastButtonReading[i]) {
            lastButtonChange[i] = millis();
        }

        // Only accept a stable button state
        if (millis() - lastButtonChange[i] > BUTTON_DEBOUNCE) {
            if (reading != buttonState[i]) {
                buttonState[i] = reading;
                if (buttonState[i] == LOW) {
                    handleObjectButton(i);
                }
            }
        }
        lastButtonReading[i] = reading;
    }

    // Monitor the IR break beam return sensor
    int beamState = digitalRead(RETURN_BEAM_PIN);

    // Cancel return mode if the user becomes late
    if (sessionMode == 3 &&
        activeBorrower >= 0 &&
        users[activeBorrower].isLATE) {

        sessionMode = 0;
        returnItem = -1;
        beamWasBroken = false;

        playAccessDenied();

        showMessage("RETURN", "TOO LATE", "SEE ADMIN");
    }

    // Only process returns during an authenticated return session
    if (sessionMode == 3 &&
        activeBorrower >= 0 &&
        returnItem >= 0 &&
        !returnUpdatePending) {

        if (beamState != lastBeamState) {

            // Equipment has entered the return opening
            if (beamState == LOW) {

                Serial.println("RETURN IN PROGRESS");

                beamWasBroken = true;
            }

            // Equipment has passed through the return opening
            else if (beamWasBroken) {

                Serial.println("ITEM PASSED THROUGH BEAM");

                beamWasBroken = false;

                publishReturn();
            }
        }
    }
    else {

    // Ignore beam interruptions outside return mode
    beamWasBroken = false;
    }

    // Always track the current beam state
    lastBeamState = beamState;

   // Request saved users once after startup
   static unsigned long loopStartTime = millis();

   //if we are on time and ready to begin, lookup the user records
    if (!userRequestSent && Particle.connected() && millis() - loopStartTime >= 3000) {
        userRequestSent = true;
        //Serial.println("Requesting user records from Losant...");
        Particle.publish("it_users_request", "load");
    }

    //Does not proceed until the full database is loaded
    if (!accountsLoaded) {
        return;
    }
    //if no card is available, do nothing
    if (!mfrc522.PICC_IsNewCardPresent()) {
        return;
    }
    if (!mfrc522.PICC_ReadCardSerial()) {
        return;
    }

    //Prepare to grab the ID of any scanned card
    String scanId = "";
    for (byte i = 0; i < mfrc522.uid.size; i++) {
        if (i > 0) {
            scanId += " ";
        }
        if (mfrc522.uid.uidByte[i] < 0x10) {
            scanId += "0";
        }
        scanId += String(mfrc522.uid.uidByte[i], HEX);
    }
   
    //Clean up card ID text and present output based on current database for admin
    scanId.toUpperCase(); 
   /*Serial.println("**************************");
    Serial.print("Scanned UID: ");
    Serial.println(scanId);
    Serial.println("**************************");*/

    //begin search for user connected to the RFID card
    bool userFound = false;
    
    for (int i = 0; i < NUM_USERS; i++) {
        if (scanId == users[i].rfidUID) { //attempts to find RFIDS tag info in the database
            userFound = true;
            //If this user is already logged in, log them out
            //If they have checked out an item, they must close the cabinet before logging out
            if (activeBorrower == i) {
                if (checkoutConfirmed && (cabinetState == HIGH) ) { //if a full checkout is complete, make sure the cabinet is closed before logging out
                    //Serial.println("Close the cabinet before logging out.");
                    showMessage("CLOSE", "CABINET", "FIRST");
                    break;
                }
                else if ( (!checkoutConfirmed) || (checkoutConfirmed && cabinetState == LOW) ) { //If the user has not checked out an item, or if they have and the cabinet is closed, log them out
                    //Serial.print("Goodbye!");
                    //Return to initial state for checkout system
                    activeBorrower = -1;
                    selectedObject = -1;
                    checkoutConfirmed = false;
                    itemStatus = 0;
                    sessionMode = 0;
                    returnItem = -1;
                    beamWasBroken = false;

                    showMessage("Goodbye!", "", "");
                    delay(3000);//wait 3 seconds to confirm user logout then return to main page. DO NOT allow any other commands during this time
                    showMessage("IT LOANS", "SCAN CARD", "");
                    break; //break out of loop and start the process over again to wait for the next user to scan in
                }
            }
            if (activeBorrower != -1) { //If we are logged in as user x, but user y scans in... (-1 is the flag for NO CURRENT active user)
                //Serial.print("Station in use by: ");
                //Serial.println(users[activeBorrower].userID);
                playAccessDenied();
                showMessage("WRONG ACTIVE USER", "PLEASE", "LOG OUT FIRST"); //let user y know they must wait
                break;
            }
            //testing output for identified users
            //prints test result of users history
           /* Serial.print("User: ");
            Serial.println(users[i].userID);
            Serial.print("Late Returns: ");
            Serial.println(users[i].lateCOUNT);*/

            //Check if the user is CURRENTLY flagged for a late return. If so, deny access and prompt them to speak to an admin
            //deprecated method of checking late returns, will be updated
            if (users[i].isLATE) {
                //Serial.println("ACCOUNT RESTRICTED");
                //Serial.println("ACCESS DENIED");
                playAccessDenied();
                showMessage(users[i].userID, "USER", "LATE!        Return your item!"); // extra space is workaround for small display screen
            }
            else {//If no errors or outstanding late issues, allow the user to log in and proceed with checkout
                //Serial.println("ACCOUNT ACTIVE");
                //Serial.println("ACCESS GRANTED");
                
                // Log in and prepare for the authenticated user            
                activeBorrower = i;
                selectedObject = -1;
                checkoutConfirmed = false;
                itemStatus = 0;
                //Serial.print("User logged in: ");
                //Serial.println(users[activeBorrower].userID);
                playAccessGranted();
                showMessage(users[i].userID, "ACCESS", "GRANTED");
                delay(3000); //Give system time to confirm user login before proceeding to the next step
                requestActiveLoan();//Once we know the user is logged in, we can check their account for any active loans to determine what instructions they'll get       
            }
            // Check repeated late returns and "bad" users
            if (users[i].lateCOUNT >= 3 && users[i].isLATE) { 
                //Serial.println("USER FLAGGED");
                //Serial.println("Please speak to your admin!"); 
                showMessage("SPEAK TO", "ADMIN", "DENIED");//This will prompt user to request an override from admin. Admin will do this via Blynk
            }
            break; //once the system knows who the user is and what they should do, we can break out of the loop
        }
    }
    //if the card we read is not in the data base, then deny access entirely
    if (userFound == false) {
        //Serial.println("UNKNOWN CARD");
        //Serial.println("ACCESS DENIED");
        playAccessDenied();
        showMessage("ERROR", "UNKNOWN CARD", "DENIED");
    }
    mfrc522.PICC_HaltA();//end the current card reading to prep for next user
}
