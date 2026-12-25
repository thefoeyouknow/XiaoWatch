package com.xiaowatch.companion.data

import android.content.Context
import androidx.room.Dao
import androidx.room.Database
import androidx.room.Entity
import androidx.room.Insert
import androidx.room.OnConflictStrategy
import androidx.room.PrimaryKey
import androidx.room.Query
import androidx.room.Room
import androidx.room.RoomDatabase
import kotlinx.coroutines.flow.Flow

@Entity(tableName = "activity_buckets")
data class ActivityBucketEntity(
    @PrimaryKey val bucketEpochSec: Long,
    val steps: Int,
    val hrm: Int,
    val dateIso: String,   // yyyy-MM-dd (local time)
    val hourOfDay: Int     // 0..23
)

@Entity(tableName = "heart_rate_samples")
data class HeartRateEntity(
    @PrimaryKey val timestampMs: Long,
    val bpm: Int,
    val spo2: Int = 0
)

data class HourlyStepSum(
    val hourOfDay: Int,
    val totalSteps: Int
)

data class DailyStepSum(
    val dateIso: String,
    val totalSteps: Int,
    val avgHrm: Int
)

@Dao
interface ActivityDao {
    @Insert(onConflict = OnConflictStrategy.REPLACE)
    suspend fun upsertBucket(bucket: ActivityBucketEntity)

    @Insert(onConflict = OnConflictStrategy.REPLACE)
    suspend fun upsertBuckets(buckets: List<ActivityBucketEntity>)

    @Query("SELECT * FROM activity_buckets WHERE bucketEpochSec = :bucketEpochSec LIMIT 1")
    suspend fun getBucket(bucketEpochSec: Long): ActivityBucketEntity?

    @Query("SELECT MAX(bucketEpochSec) FROM activity_buckets")
    suspend fun getLatestBucketEpochSec(): Long?

    @Query(
        "SELECT hourOfDay, COALESCE(SUM(steps), 0) AS totalSteps " +
            "FROM activity_buckets WHERE dateIso = :dateIso GROUP BY hourOfDay ORDER BY hourOfDay ASC"
    )
    fun observeHourlySteps(dateIso: String): Flow<List<HourlyStepSum>>

    @Query("SELECT COALESCE(SUM(steps), 0) FROM activity_buckets WHERE dateIso = :dateIso")
    fun observeDailyTotal(dateIso: String): Flow<Int>

    @Query(
        "SELECT dateIso, COALESCE(SUM(steps), 0) AS totalSteps, " +
            "COALESCE(AVG(CASE WHEN hrm > 0 THEN hrm ELSE NULL END), 0) AS avgHrm " +
            "FROM activity_buckets WHERE dateIso >= :sinceDateIso " +
            "GROUP BY dateIso ORDER BY dateIso ASC"
    )
    fun observeDailySummaries(sinceDateIso: String): Flow<List<DailyStepSum>>

    @Insert(onConflict = OnConflictStrategy.REPLACE)
    suspend fun insertHeartRate(sample: HeartRateEntity)

    @Query("SELECT * FROM heart_rate_samples ORDER BY timestampMs DESC LIMIT 1")
    fun observeLatestHeartRate(): Flow<HeartRateEntity?>

    @Query("SELECT * FROM heart_rate_samples WHERE timestampMs >= :sinceMs ORDER BY timestampMs ASC")
    fun observeHeartRateSince(sinceMs: Long): Flow<List<HeartRateEntity>>

    @Query("DELETE FROM activity_buckets")
    suspend fun clearAllBuckets()
}

@Database(
    entities = [ActivityBucketEntity::class, HeartRateEntity::class],
    version = 1,
    exportSchema = false
)
abstract class XiaoWatchDatabase : RoomDatabase() {
    abstract fun activityDao(): ActivityDao

    companion object {
        @Volatile
        private var instance: XiaoWatchDatabase? = null

        fun getInstance(context: Context): XiaoWatchDatabase =
            instance ?: synchronized(this) {
                instance ?: Room.databaseBuilder(
                    context.applicationContext,
                    XiaoWatchDatabase::class.java,
                    "xiaowatch.db"
                ).fallbackToDestructiveMigration(dropAllTables = true)
                    .build()
                    .also { instance = it }
            }
    }
}
